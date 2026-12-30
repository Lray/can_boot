#include "download.h"

#include "boot_config.h"
#include "eeprom_emul.h"
#include "erase_job.h"
#include "flash_map.h"
#include "stm32u5xx_hal.h"

#include <stddef.h>
#include <string.h>

typedef enum
{
    DOWNLOAD_STATE_IDLE = 0,
    DOWNLOAD_STATE_PREPARING,
    DOWNLOAD_STATE_READY,
    DOWNLOAD_STATE_TRANSFERRING,
    DOWNLOAD_STATE_COMPLETE,
    DOWNLOAD_STATE_PREPARATION_FAILED,
} download_state_t;

typedef struct
{
    download_state_t state;
    uint8_t next_block_sequence_counter;
    uint32_t received;
    uint32_t image_size;
} download_session_t;

uint64_t fw_update[2];
static download_session_t s_download;

EE_Status FirmwareUpdate_Write(void)
{
    if (HAL_FLASH_Unlock() != HAL_OK)
        return EE_WRITE_ERROR;

    EE_Status status = EE_WriteVariable96bits(FW_UPDATE_VADDR, fw_update);
    if (status == EE_CLEANUP_REQUIRED)
        status = EE_CleanUp();

    if (HAL_FLASH_Lock() != HAL_OK)
        return EE_WRITE_ERROR;

    return status;
}

static void Download_Reset(void)
{
    (void)memset(&s_download, 0, sizeof(s_download));
    s_download.state = DOWNLOAD_STATE_IDLE;
    s_download.next_block_sequence_counter = 0x01U;
}

void Download_Init(void)
{
    Download_Abort();
}

void Download_Abort(void)
{
    EraseJob_Reset();
    Download_Reset();
}

download_result_t Download_Prepare(void)
{
    if ((s_download.state != DOWNLOAD_STATE_IDLE) &&
        (s_download.state != DOWNLOAD_STATE_PREPARATION_FAILED))
    {
        return DOWNLOAD_RESULT_SEQUENCE_ERROR;
    }

    Download_Reset();
    if (EraseJob_Start(BOOT_TARGET_SLOT) != 0)
    {
        return DOWNLOAD_RESULT_PROGRAMMING_FAILURE;
    }

    s_download.state = DOWNLOAD_STATE_PREPARING;
    return DOWNLOAD_RESULT_OK;
}

void Download_Poll(void)
{
    erase_job_status_t status;

    if (s_download.state != DOWNLOAD_STATE_PREPARING)
    {
        return;
    }

    status = EraseJob_Poll();
    if (status == ERASE_JOB_STATUS_PENDING)
    {
        return;
    }
    if (status == ERASE_JOB_STATUS_COMPLETE)
    {
        s_download.state = DOWNLOAD_STATE_READY;
        return;
    }

    Download_Reset();
    s_download.state = DOWNLOAD_STATE_PREPARATION_FAILED;
}

download_preparation_status_t Download_GetPreparationStatus(void)
{
    switch (s_download.state)
    {
        case DOWNLOAD_STATE_PREPARING:
            return DOWNLOAD_PREPARATION_PENDING;

        case DOWNLOAD_STATE_READY:
        case DOWNLOAD_STATE_TRANSFERRING:
        case DOWNLOAD_STATE_COMPLETE:
            return DOWNLOAD_PREPARATION_READY;

        case DOWNLOAD_STATE_PREPARATION_FAILED:
            return DOWNLOAD_PREPARATION_FAILED;

        case DOWNLOAD_STATE_IDLE:
        default:
            return DOWNLOAD_PREPARATION_IDLE;
    }
}

download_result_t Download_Begin(uint32_t image_size)
{
    const struct flash_area *area = NULL;
    int area_id = -1;

    if (image_size == 0U)
    {
        return DOWNLOAD_RESULT_OUT_OF_RANGE;
    }
    if (s_download.state == DOWNLOAD_STATE_PREPARATION_FAILED)
    {
        return DOWNLOAD_RESULT_PROGRAMMING_FAILURE;
    }
    if (s_download.state == DOWNLOAD_STATE_COMPLETE)
    {
        return DOWNLOAD_RESULT_SEQUENCE_ERROR;
    }
    if (s_download.state != DOWNLOAD_STATE_READY)
    {
        return DOWNLOAD_RESULT_NOT_READY;
    }

    area_id = flash_area_id_from_multi_image_slot(0, BOOT_TARGET_SLOT);
    if ((area_id < 0) || (flash_area_open((uint8_t)area_id, &area) != 0))
    {
        return DOWNLOAD_RESULT_OUT_OF_RANGE;
    }
    if (image_size > flash_area_get_size(area))
    {
        flash_area_close(area);
        return DOWNLOAD_RESULT_OUT_OF_RANGE;
    }
    flash_area_close(area);

    uint8_t *const record = (uint8_t *)fw_update;
    if (record[FW_OFF_FORMAT] != FW_FORMAT || record[FW_OFF_STATE] != FW_IDLE)
        return DOWNLOAD_RESULT_PROGRAMMING_FAILURE;
    record[FW_OFF_STATE] = FW_DOWNLOADING;
    record[FW_OFF_RESULT] = FW_INITIAL;
    record[FW_OFF_SLOT] = BOOT_TARGET_SLOT;
    if (FirmwareUpdate_Write() != EE_OK) {
        record[FW_OFF_FORMAT] = 0U;
        return DOWNLOAD_RESULT_PROGRAMMING_FAILURE;
    }

    s_download.image_size = image_size;
    s_download.state = DOWNLOAD_STATE_TRANSFERRING;
    return DOWNLOAD_RESULT_OK;
}

download_result_t Download_Transfer(uint8_t block_sequence_counter,
                                    const uint8_t *payload,
                                    uint16_t length)
{
    const struct flash_area *area = NULL;
    uint32_t remaining = 0U;
    uint32_t next_received = 0U;
    int area_id = -1;

    if (s_download.state != DOWNLOAD_STATE_TRANSFERRING)
    {
        return DOWNLOAD_RESULT_SEQUENCE_ERROR;
    }
    if ((payload == NULL) || (length == 0U) ||
        (length > DOWNLOAD_MAX_TRANSFER_PAYLOAD))
    {
        return DOWNLOAD_RESULT_INCORRECT_LENGTH;
    }
    if (block_sequence_counter != s_download.next_block_sequence_counter)
    {
        return DOWNLOAD_RESULT_WRONG_BLOCK_SEQUENCE;
    }
    if (s_download.received == s_download.image_size)
    {
        return DOWNLOAD_RESULT_SEQUENCE_ERROR;
    }
    remaining = s_download.image_size - s_download.received;
    if (length > remaining)
    {
        return DOWNLOAD_RESULT_TRANSFER_SUSPENDED;
    }

    area_id = flash_area_id_from_multi_image_slot(0, BOOT_TARGET_SLOT);
    if ((area_id < 0) || (flash_area_open((uint8_t)area_id, &area) != 0))
    {
        return DOWNLOAD_RESULT_OUT_OF_RANGE;
    }
    if (flash_area_write(area, s_download.received, payload, length) != 0)
    {
        flash_area_close(area);
        return DOWNLOAD_RESULT_PROGRAMMING_FAILURE;
    }
    flash_area_close(area);

    next_received = s_download.received + length;
    s_download.received = next_received;
    s_download.state = DOWNLOAD_STATE_TRANSFERRING;
    s_download.next_block_sequence_counter =
        (uint8_t)(s_download.next_block_sequence_counter + 1U);
    return DOWNLOAD_RESULT_OK;
}

download_result_t Download_Exit(void)
{
    if (s_download.state != DOWNLOAD_STATE_TRANSFERRING)
    {
        return DOWNLOAD_RESULT_SEQUENCE_ERROR;
    }
    if (s_download.received != s_download.image_size)
    {
        return DOWNLOAD_RESULT_SEQUENCE_ERROR;
    }

    uint8_t *const record = (uint8_t *)fw_update;
    if (record[FW_OFF_FORMAT] != FW_FORMAT || record[FW_OFF_STATE] != FW_DOWNLOADING ||
        record[FW_OFF_SLOT] != BOOT_TARGET_SLOT)
        return DOWNLOAD_RESULT_PROGRAMMING_FAILURE;
    record[FW_OFF_STATE] = FW_DOWNLOADED;
    if (FirmwareUpdate_Write() != EE_OK) {
        record[FW_OFF_FORMAT] = 0U;
        return DOWNLOAD_RESULT_PROGRAMMING_FAILURE;
    }

    s_download.state = DOWNLOAD_STATE_COMPLETE;
    return DOWNLOAD_RESULT_OK;
}
