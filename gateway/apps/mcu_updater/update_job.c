#include "update_job.h"

#include <stdbool.h>
#include <stdio.h>

#include "byte_order.h"
#include "ota_executor.h"
#include "profile.h"
#include "uds_client.h"
#include "util.h"

#define MCU_UPDATE_EXIT_PACKAGE_POLICY 12
#define MCU_UPDATE_EXIT_TRANSPORT 21
#define MCU_UPDATE_EXIT_EXECUTION 22
#define MCU_UPDATE_EXIT_INTERNAL 28
#define MCUBOOT_IMAGE_MAGIC 0x96F3B83Du
#define MCUBOOT_IMAGE_HEADER_MIN 32u

bool mcu_update_run_image(int image_fd, uint32_t image_size, const McuUpdateConfig_t *config)
{
    OtaExecutorConfig_t executor_config = {0};
    uint8_t header[MCUBOOT_IMAGE_HEADER_MIN];
    uint16_t header_size;
    UdsClient client;
    uint64_t operation_deadline_ms;           //超时时间
    bool executor_ran = false;
    int rc = MCU_UPDATE_EXIT_INTERNAL;

    if (image_fd < 0 || config == NULL ||
        config->can_ifname == NULL || config->token_tee == NULL)
    {
        goto out;
    }
    rc = MCU_UPDATE_EXIT_PACKAGE_POLICY;
    operation_deadline_ms = util_monotonic_ms() + MCU_UPDATE_TOTAL_TIMEOUT_MS;
    if (image_size < sizeof(header) ||
        util_pread_exact(image_fd, header, sizeof(header), 0) != 0 ||
        byte_order_get_u32_le(header) != MCUBOOT_IMAGE_MAGIC)
    {
        goto out;
    }
    header_size = byte_order_get_u16_le(header + 8u);
    if (header_size < sizeof(header) || header_size > image_size)
    {
        goto out;
    }
    if (uds_client_init(&client, config->can_ifname) != 0)
    {
        rc = MCU_UPDATE_EXIT_TRANSPORT;
        goto out;
    }
    uds_client_set_operation_deadline(&client, operation_deadline_ms);
    executor_config.client = &client;
    executor_config.token_tee = config->token_tee;
    executor_ran = true;
    rc = ota_executor_run(&executor_config, image_fd, image_size)
             ? 0
             : MCU_UPDATE_EXIT_EXECUTION;

out:
    if (!executor_ran)
    {
        fprintf(stderr, "mcu-updater: outcome=FAILED code=%d\n", rc);
    }
    return rc == 0;
}
