#include "transfer.h"

#include <stdio.h>

#include "profile.h"
#include "util.h"

static int wait_for_erase_completion(UdsClient *client)
{
    uint64_t deadline = util_monotonic_ms() + DOWNLOAD_PREPARATION_TIMEOUT_MS;
    bool complete = false;
    int rc = uds_erase_memory(client);

    if (rc != 0)
    {
        return rc;
    }
    do
    {
        uint64_t now_ms = util_monotonic_ms();

        rc = uds_erase_memory_results(client, &complete);
        if (rc == 0 && complete)
        {
            return 0;
        }
        /* RequestRoutineResults before results are ready returns NRC 0x24. */
        if (rc != 0 && rc != UDS_NRC_RequestSequenceError)
        {
            return rc;
        }
        if (now_ms >= deadline ||
            util_sleep_ms(DOWNLOAD_PREPARATION_POLL_MS) != 0)
        {
            return UDS_ERR_TIMEOUT;
        }
    } while (true);
}

int transfer_execute(UdsClient *client, int image_fd, uint32_t image_size)
{
    uint8_t block[TRANSFER_BLOCK_PAYLOAD];
    uint16_t max_block_len = 0u;
    uint16_t chunk_limit = 0u;
    uint32_t offset = 0u;
    uint8_t block_sequence = 1u;
    uint64_t last_tester_present_ms = 0u;
    int rc = 0;

    if (client == NULL || image_fd < 0 || image_size == 0u)
    {
        return TRANSFER_ERR_INVALID_ARG;
    }

    rc = wait_for_erase_completion(client);
    if (rc != 0)
    {
        fprintf(stderr, "mcu-update-engine: prepare-download failed rc=%d nrc=0x%02X\n",
                rc, client->last_nrc);
        return rc;
    }

    rc = uds_request_download(client,
                              image_size,
                              &max_block_len);
    if (rc != 0)
    {
        fprintf(stderr, "mcu-update-engine: request-download failed rc=%d nrc=0x%02X\n",
                rc, client->last_nrc);
        return rc;
    }
    if (max_block_len <= 2u)
    {
        return TRANSFER_ERR_BLOCK_PAYLOAD;
    }
    chunk_limit = (uint16_t)(max_block_len - 2u);
    if (chunk_limit > TRANSFER_BLOCK_PAYLOAD)
    {
        chunk_limit = TRANSFER_BLOCK_PAYLOAD;
    }
    last_tester_present_ms = util_monotonic_ms();

    while (offset < image_size)
    {
        uint32_t remaining = image_size - offset;
        uint16_t chunk = (uint16_t)(remaining > chunk_limit
                                        ? chunk_limit
                                        : remaining);

        if (util_monotonic_ms() - last_tester_present_ms >=
            UDS_TESTER_PRESENT_INTERVAL_MS)
        {
            rc = uds_tester_present(client);
            if (rc != 0)
            {
                return rc;
            }
            last_tester_present_ms = util_monotonic_ms();
        }
        if (util_pread_exact(image_fd, block, chunk, offset) != 0)
        {
            fprintf(stderr, "mcu-update-engine: image read failed offset=%u\n", offset);
            return TRANSFER_ERR_SYSTEM;
        }
        rc = uds_transfer_data(client, block_sequence, block, chunk);
        if (rc != 0)
        {
            fprintf(stderr, "mcu-update-engine: transfer-data failed seq=%u rc=%d nrc=0x%02X\n",
                    block_sequence, rc, client->last_nrc);
            return rc;
        }
        offset += chunk;
        block_sequence++;
    }

    rc = uds_request_transfer_exit(client);
    if (rc != 0)
    {
        fprintf(stderr, "mcu-update-engine: transfer-exit failed rc=%d nrc=0x%02X\n",
                rc, client->last_nrc);
        return rc;
    }

    return 0;
}
