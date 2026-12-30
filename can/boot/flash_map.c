#include <stdbool.h>
#include <stddef.h>
#include <string.h>

#include "stm32u5xx_hal.h"
#include "stm32u5xx_hal_flash_ex.h"

#include "boot_config.h"
#include "flash_map.h"
#include "sysflash.h"

#define FLASH_PROGRAM_UNIT 16U

bool flash_area_buffer_erased(const uint8_t *data, uint32_t length)
{
    uint32_t index = 0U;

    for (index = 0U; index < length; index++)
    {
        if (data[index] != 0xFFU)
        {
            return false;
        }
    }

    return true;
}

static struct flash_area bootloader = {
    .fa_id = FLASH_AREA_BOOTLOADER,
    .fa_device_id = FLASH_DEVICE_INTERNAL_FLASH,
    .fa_off = CY_BOOTLOADER_START_ADDRESS,
    .fa_size = CY_BOOT_BOOTLOADER_SIZE
};
static struct flash_area primary_1 = {
    .fa_id = FLASH_AREA_IMAGE_0,
    .fa_device_id = FLASH_DEVICE_INTERNAL_FLASH,
    .fa_off = CY_FLASH_BASE + CY_BOOT_PRIMARY_1_OFFSET,
    .fa_size = CY_BOOT_PRIMARY_1_SIZE
};
static struct flash_area secondary_1 = {
    .fa_id = FLASH_AREA_IMAGE_1,
    .fa_device_id = FLASH_DEVICE_INTERNAL_FLASH,
    .fa_off = CY_FLASH_BASE + CY_BOOT_SECONDARY_1_OFFSET,
    .fa_size = CY_BOOT_SECONDARY_1_SIZE
};
static struct flash_area *const boot_area_descs[] = {
    &bootloader, &primary_1, &secondary_1, NULL
};

int flash_area_open(uint8_t id, const struct flash_area **fa)
{
    uint32_t index = 0U;

    if (fa == NULL)
    {
        return -1;
    }

    *fa = NULL;
    while (boot_area_descs[index] != NULL)
    {
        if (id == boot_area_descs[index]->fa_id)
        {
            *fa = boot_area_descs[index];
            return 0;
        }

        index++;
    }

    return -1;
}

void flash_area_close(const struct flash_area *fa)
{
    (void)fa;
}

int flash_area_id_from_multi_image_slot(int image_index, int slot)
{
    (void)image_index;

    switch (slot)
    {
        case SLOT_A:
            return FLASH_AREA_IMAGE_0;

        case SLOT_B:
            return FLASH_AREA_IMAGE_1;

        default:
            return -1;
    }
}

int flash_area_erase(const struct flash_area *fa, uint32_t off, uint32_t len)
{
    if (fa != (BOOT_TARGET_SLOT == SLOT_A ? &primary_1 : &secondary_1) ||
        len == 0U || off > fa->fa_size || len > fa->fa_size - off ||
        off % FLASH_PAGE_SIZE || len % FLASH_PAGE_SIZE) return -1;

    FLASH_EraseInitTypeDef erase = {
        .TypeErase = FLASH_TYPEERASE_PAGES,
        .Banks = BOOT_TARGET_SLOT == SLOT_A ? FLASH_BANK_1 : FLASH_BANK_2,
        .Page = ((fa->fa_off - CY_FLASH_BASE + off) % (CY_FLASH_SIZE / 2U)) / FLASH_PAGE_SIZE,
        .NbPages = len / FLASH_PAGE_SIZE
    };
    uint32_t error;
    if (HAL_FLASH_Unlock() != HAL_OK) return -1;
    HAL_StatusTypeDef rc = HAL_FLASHEx_Erase(&erase, &error);
    return HAL_FLASH_Lock() == HAL_OK && rc == HAL_OK ? 0 : -1;
}

int flash_area_write(const struct flash_area *fa,
                     uint32_t off,
                     const void *source,
                     uint32_t len)
{
    uint32_t write_start_addr = 0U;
    uint32_t index = 0U;
    HAL_StatusTypeDef result = HAL_OK;
    const uint8_t *bytes = (const uint8_t *)source;

    if (!source || (fa != &primary_1 && fa != &secondary_1) ||
        len == 0U || off > fa->fa_size || len > fa->fa_size - off) return -1;
    if (fa == (BOOT_ACTIVE_SLOT == SLOT_A ? &primary_1 : &secondary_1) &&
        (off != BOOT_IMAGE_CONFIRM_OFFSET ||
         len != BOOT_IMAGE_CONFIRM_FIELD_SIZE ||
         bytes[0] != BOOT_IMAGE_CONFIRM_FLAG_SET ||
         !flash_area_buffer_erased(bytes + 1, len - 1U))) return -1;

    write_start_addr = fa->fa_off + off;
    if (((write_start_addr % FLASH_PROGRAM_UNIT) != 0U) ||
        ((len % FLASH_PROGRAM_UNIT) != 0U))
    {
        return -1;
    }

    if (HAL_FLASH_Unlock() != HAL_OK)
    {
        return -1;
    }

    for (index = 0U; index < len; index += FLASH_PROGRAM_UNIT)
    {
        uint32_t quadword[4] = {0};
        uint8_t destination[FLASH_PROGRAM_UNIT] = {0};

        if (flash_area_buffer_erased(&bytes[index], FLASH_PROGRAM_UNIT))
        {
            continue;
        }

        memcpy(destination,
               (const void *)(write_start_addr + index),
               sizeof(destination));
        if (!flash_area_buffer_erased(destination, FLASH_PROGRAM_UNIT))
        {
            result = HAL_ERROR;
            break;
        }

        memcpy(quadword, &bytes[index], FLASH_PROGRAM_UNIT);
        result = HAL_FLASH_Program(FLASH_TYPEPROGRAM_QUADWORD,
                                   write_start_addr + index,
                                   (uint32_t)quadword);
        if (result != HAL_OK)
        {
            break;
        }
    }

    return HAL_FLASH_Lock() == HAL_OK && result == HAL_OK ? 0 : -1;
}

int flash_area_read(const struct flash_area *fa,
                    uint32_t off,
                    void *destination,
                    uint32_t len)
{
    uint32_t address = 0U;

    if ((fa == NULL) || (destination == NULL) || (len == 0U))
    {
        return -1;
    }

    if (off > fa->fa_size || len > fa->fa_size - off)
    {
        return -1;
    }

    if (fa->fa_device_id != FLASH_DEVICE_INTERNAL_FLASH)
    {
        return -1;
    }

    address = fa->fa_off + off;
    memcpy(destination, (const void *)address, len);
    return 0;
}

int flash_area_get_sector(const struct flash_area *fa,
                          uint32_t off,
                          struct flash_sector *sector)
{
    if ((fa == NULL) || (sector == NULL) || (off >= fa->fa_size))
    {
        return -1;
    }

    sector->fs_off = (off / FLASH_PAGE_SIZE) * FLASH_PAGE_SIZE;
    sector->fs_size = FLASH_PAGE_SIZE;
    return 0;
}
