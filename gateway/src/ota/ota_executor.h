#ifndef OTA_EXECUTOR_H
#define OTA_EXECUTOR_H

#include <stdbool.h>

#include <stdint.h>
#include "security_token_tee.h"
#include "uds_client.h"

typedef struct
{
    UdsClient *client;
    SecurityTokenTee_t *token_tee;
} OtaExecutorConfig_t;

/**
 * Execute one received image through the MCU update lifecycle.
 *
 * @return true when the MCU reports update success, false otherwise.
 */
bool ota_executor_run(const OtaExecutorConfig_t *config,
                      int image_fd, uint32_t image_size);

#endif
