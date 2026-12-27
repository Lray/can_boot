#ifndef MCU_UPDATE_JOB_H
#define MCU_UPDATE_JOB_H

#include <stdbool.h>
#include <stdint.h>

#include "security_token_tee.h"

typedef struct
{
    const char *can_ifname;
    SecurityTokenTee_t *token_tee;
} McuUpdateConfig_t;

/**
 * Run one update from the caller's completed memfd; ownership stays with the caller.
 *
 * @return true when the MCU confirmed the new image, false on any failure.
 */
bool mcu_update_run_image(int image_fd, uint32_t image_size, const McuUpdateConfig_t *config);

#endif
