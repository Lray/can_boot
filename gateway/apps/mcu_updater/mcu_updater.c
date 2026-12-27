#include <errno.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>
#include <zmq.h>

#include "profile.h"
#include "security_token_tee.h"
#include "update_job.h"

#define MCU_UPDATER_CAN_IFNAME "awlink0"
#define MCU_UPDATER_MAX_DATA (64u * 1024u)
#define MCU_UPDATER_MAX_IMAGE_SIZE (128u * 1024u)
#define REMOTE_HANDLER_ENDPOINT "ipc:///run/mcu-update/remote-handler/image-install"
#define REMOTE_HANDLER_CMD_MAX 96u
#define REMOTE_MESSAGE_FRAMES 2u
#define REMOTE_FRAME_COMMAND 0u
#define REMOTE_FRAME_BODY 1u

struct RHmsg
{
    zmq_msg_t frame[REMOTE_MESSAGE_FRAMES];
};

static void RHmsg_close(struct RHmsg *message)
{
    size_t i;

    for (i = 0u; i < REMOTE_MESSAGE_FRAMES; ++i)
    {
        zmq_msg_close(&message->frame[i]);
    }
}

static int RHmsg_receive(void *socket,
                         char *command, size_t command_capacity,
                         uint8_t *body, size_t body_capacity,
                         size_t *command_length, size_t *body_length)
{
    struct RHmsg message;
    size_t i;
    int rc = -1;

    if (zmq_msg_init(&message.frame[REMOTE_FRAME_COMMAND]) != 0)
    {
        return -1;
    }
    if (zmq_msg_init(&message.frame[REMOTE_FRAME_BODY]) != 0)
    {
        zmq_msg_close(&message.frame[REMOTE_FRAME_COMMAND]);
        return -1;
    }
    for (i = 0u; i < REMOTE_MESSAGE_FRAMES; ++i)
    {
        if (zmq_msg_recv(&message.frame[i], socket, 0) < 0 ||
            (i == REMOTE_FRAME_COMMAND && !zmq_msg_more(&message.frame[i])) ||
            (i == REMOTE_FRAME_BODY && zmq_msg_more(&message.frame[i])))
        {
            goto out;
        }
    }

    *command_length = zmq_msg_size(&message.frame[REMOTE_FRAME_COMMAND]);
    *body_length = zmq_msg_size(&message.frame[REMOTE_FRAME_BODY]);
    if (*command_length >= command_capacity || *body_length > body_capacity)
    {
        goto out;
    }
    memcpy(command, zmq_msg_data(&message.frame[REMOTE_FRAME_COMMAND]),
           *command_length);
    command[*command_length] = '\0';
    if (*body_length != 0u)
    {
        memcpy(body, zmq_msg_data(&message.frame[REMOTE_FRAME_BODY]), *body_length);
    }
    rc = 0;

out:
    RHmsg_close(&message);
    return rc;
}

static int RHmsg_send_ack(void *socket, const char *reply)
{
    return zmq_send(socket, reply, strlen(reply), 0) < 0 ? -1 : 0;
}

//解析zmq的init命令，获取固件大小
static int parse_init_size(const char *command, size_t command_len,
                           uint32_t *size_out)
{
    uint64_t value = 0u;
    size_t index;

    if (command == NULL || size_out == NULL || command_len <= 5u ||
        memcmp(command, "INIT:", 5u) != 0 ||
        (command_len > 6u && command[5] == '0'))
    {
        return -1;
    }
    for (index = 5u; index < command_len; ++index)
    {
        char digit = command[index];

        if (digit < '0' || digit > '9' ||
            value > (UINT64_MAX - (uint64_t)(digit - '0')) / 10u)
        {
            return -1;
        }
        value = (value * 10u) + (uint64_t)(digit - '0');
    }
    if (value == 0u || value > MCU_UPDATER_MAX_IMAGE_SIZE)
    {
        return -1;
    }
    *size_out = (uint32_t)value;
    return 0;
}

static int write_all(int fd, const uint8_t *buffer, size_t length)
{
    size_t offset = 0u;

    while (offset < length)
    {
        ssize_t count = write(fd, buffer + offset, length - offset);

        if (count < 0)
        {
            if (errno == EINTR)
            {
                continue;
            }
            return -1;
        }
        if (count == 0)
        {
            return -1;
        }
        offset += (size_t)count;
    }
    return 0;
}

static int install_remote_image(void *socket,
                                SecurityTokenTee_t *token_tee)
{
    char command[REMOTE_HANDLER_CMD_MAX];
    uint8_t body[MCU_UPDATER_MAX_DATA];
    uint32_t expected_size = 0u;
    uint32_t received_size = 0u;
    size_t command_len = 0u;
    size_t body_len = 0u;
    int image_fd = -1;
    int rc;

    if (RHmsg_receive(socket, command, sizeof(command), body, sizeof(body),
                      &command_len, &body_len) != 0)
    {
        fprintf(stderr, "mcu-updater: remote receive failure\n");
        return -1;
    }
    if (body_len != 0u ||
        parse_init_size(command, command_len, &expected_size) != 0)
    {
        return RHmsg_send_ack(socket, "NACK");
    }
    image_fd = memfd_create("mcu-update-image", MFD_CLOEXEC);
    if (image_fd < 0)
    {
        return RHmsg_send_ack(socket, "NACK");
    }
    {
        char reply[32];
        int reply_len = snprintf(reply, sizeof(reply), "ACK:%u", MCU_UPDATE_REMOTE_WAIT_MS);

        rc = reply_len > 0 && (size_t)reply_len < sizeof(reply)
                 ? RHmsg_send_ack(socket, reply)
                 : -1;
    }

    while (rc == 0 && received_size < expected_size)
    {
        if (RHmsg_receive(socket, command, sizeof(command), body, sizeof(body),
                          &command_len, &body_len) != 0)
        {
            rc = -1;
            break;
        }
        if (command_len != 4u || memcmp(command, "DATA", 4u) != 0 ||
            body_len == 0u || body_len > expected_size - received_size ||
            write_all(image_fd, body, body_len) != 0)
        {
            rc = RHmsg_send_ack(socket, "NACK");
            break;
        }
        received_size += (uint32_t)body_len;
        if (received_size < expected_size)
        {
            rc = RHmsg_send_ack(socket, "ACK");
            continue;
        }
        {
            McuUpdateConfig_t config = {
                .can_ifname = MCU_UPDATER_CAN_IFNAME,
                .token_tee = token_tee,
            };

            fprintf(stderr, "mcu-updater: image received bytes=%llu\n",
                    (unsigned long long)received_size);
            rc = RHmsg_send_ack(socket,
                                mcu_update_run_image(image_fd, received_size, &config)
                                    ? "ACK" : "NACK");
        }
    }
    (void)close(image_fd);
    return rc;
}

int main(void)
{
    void *context = NULL;
    void *socket = NULL;
    SecurityTokenTee_t *token_tee = NULL;
    int linger = 0;

    if (security_token_tee_open(&token_tee) != 0)
    {
        fprintf(stderr, "mcu-updater: cannot open security-token TA\n");
        goto out;
    }
    context = zmq_ctx_new();
    if (context == NULL ||
        (socket = zmq_socket(context, ZMQ_REP)) == NULL ||
        zmq_setsockopt(socket, ZMQ_LINGER, &linger, sizeof(linger)) != 0 ||
        zmq_bind(socket, REMOTE_HANDLER_ENDPOINT) != 0)
    {
        fprintf(stderr, "mcu-updater: cannot bind remote handler endpoint\n");
        goto out;
    }
    fprintf(stderr, "mcu-updater: READY\n");

    for (;;)
    {
        if (install_remote_image(socket, token_tee) != 0)
            break;
    }

out:
    security_token_tee_close(token_tee);
    if (socket != NULL)
    {
        zmq_close(socket);
    }
    if (context != NULL)
    {
        zmq_ctx_destroy(context);
    }
    return 1;
}
