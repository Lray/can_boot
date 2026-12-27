#include "ota_executor.h"

#include <stdio.h>

#include "profile.h"
#include "transfer.h"
#include "security_access.h"

typedef enum
{
    OTA_STATE_PACKAGE_VALIDATED = 0,
    OTA_STATE_SESSION_OPEN = 1,
    OTA_STATE_AUTHORIZED = 2,
    OTA_STATE_TRANSFERRED = 3,
    OTA_STATE_RESET_SENT_OR_RESPONSE_LOST = 4,
} OtaState_t;

bool ota_executor_run(const OtaExecutorConfig_t *config,
                      int image_fd, uint32_t image_size)
{
    OtaState_t state = OTA_STATE_PACKAGE_VALIDATED;
    int rc;

    if (config == NULL || image_fd < 0 || image_size == 0u ||
        !uds_client_is_ready(config->client) || config->token_tee == NULL)
    {
        goto done;
    }
    /* 0x10 02: DiagnosticSessionControl -> Programming Session. */
    rc = uds_enter_session(config->client, SESSION_PROGRAMMING);
    if (rc != 0)
    {
        goto done;
    }
    state = OTA_STATE_SESSION_OPEN;

    rc = security_access_unlock(config->client, config->token_tee);
    if (rc != 0)
    {
        /* Diagnostic only: never emit the seed, token, or key material. */
        fprintf(stderr, "mcu-update-engine: security-access failed rc=%d nrc=0x%02X\n",
                rc, config->client->last_nrc);
        goto done;
    }
    state = OTA_STATE_AUTHORIZED;

    rc = transfer_execute(config->client, image_fd, image_size);
    if (rc != 0)
    {
        goto done;
    }
    state = OTA_STATE_TRANSFERRED;

    /* 0x11 01: MCUReset -> hard reset. */
    rc = uds_mcu_reset_hard(config->client);
    if (rc != 0 && rc != UDS_ERR_TIMEOUT)
    {
        goto done;
    }
    state = OTA_STATE_RESET_SENT_OR_RESPONSE_LOST;

done:
    /* A reset acknowledgement or a current-app self-check is not an
     * installation receipt. Withhold the final ACK until the MCU provides one. */
    fprintf(stderr, "mcu-update-engine: outcome=%s state=%u\n",
            state == OTA_STATE_RESET_SENT_OR_RESPONSE_LOST ? "UNCONFIRMED" : "FAILED",
            (unsigned int)state);
    return false;
}
