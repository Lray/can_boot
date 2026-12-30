/* USER CODE BEGIN Header */
/**
  ******************************************************************************
  * @file           : main.c
  * @brief          : Main program body
  ******************************************************************************
  * @attention
  *
  * Copyright (c) 2026 STMicroelectronics.
  * All rights reserved.
  *
  * This software is licensed under terms that can be found in the LICENSE file
  * in the root directory of this software component.
  * If no LICENSE file comes with this software, it is provided AS-IS.
  *
  ******************************************************************************
  */
/* USER CODE END Header */
/* Includes ------------------------------------------------------------------*/
#include "main.h"
#include "fdcan.h"
#include "stm32u5xx_hal_gpio.h"
#include "usart.h"
#include "gpio.h"

/* Private includes ----------------------------------------------------------*/
/* USER CODE BEGIN Includes */
#include "CO_driver.h"
#include "boot_config.h"
#include "shared/can_network.h"
#include "download.h"
#include "eeprom_emul.h"
#include "flash_map.h"
#include "isotp_stm32.h"
#include "security_access_entropy.h"
#include "sysflash.h"
#include "uds_server.h"
#include "watchdog.h"

#include <stdio.h>
#include <stdbool.h>
#include <string.h>
#include <rtthread.h>

/* USER CODE END Includes */

/* Private typedef -----------------------------------------------------------*/
/* USER CODE BEGIN PTD */

/* USER CODE END PTD */

/* Private define ------------------------------------------------------------*/
/* USER CODE BEGIN PD */
#define RESET_REASON_MASK                                                                  \
    (RCC_CSR_OBLRSTF | RCC_CSR_PINRSTF | RCC_CSR_BORRSTF | RCC_CSR_SFTRSTF | RCC_CSR_IWDGRSTF |    \
     RCC_CSR_WWDGRSTF | RCC_CSR_LPWRRSTF)

#define OTA_THREAD_STACK_SIZE 8192U
#define HEARTBEAT_THREAD_STACK_SIZE 1024U
#define WATCHDOG_THREAD_STACK_SIZE 512U
#define RESET_RESPONSE_DELAY_MS 50U
#define OTA_THREAD_PRIORITY   8U
#define HEARTBEAT_THREAD_PRIORITY 18U
#define WATCHDOG_THREAD_PRIORITY 17U
#define WATCHDOG_FEED_INTERVAL_MS 500U
#define THREAD_TIMESLICE      20U
#define CAN_RX_BUFFER_COUNT   1U
#define CAN_RX_QUEUE_CAPACITY 32U
#define CAN_TX_BUFFER_COUNT   2U
#define CAN_RX_UDS_INDEX      0U
#define CAN_TX_UDS_INDEX      0U
#define CAN_TX_HEARTBEAT_INDEX 1U

/* USER CODE END PD */

/* Private macro -------------------------------------------------------------*/
/* USER CODE BEGIN PM */

/* USER CODE END PM */

/* Private variables ---------------------------------------------------------*/

/* USER CODE BEGIN PV */

ALIGN(8) static rt_uint8_t s_ota_thread_stack[OTA_THREAD_STACK_SIZE];
ALIGN(8) static rt_uint8_t s_heartbeat_thread_stack[
    HEARTBEAT_THREAD_STACK_SIZE];
ALIGN(8) static rt_uint8_t s_watchdog_thread_stack[
    WATCHDOG_THREAD_STACK_SIZE];
static struct rt_thread s_ota_thread;
static struct rt_thread s_heartbeat_thread;
static struct rt_thread s_watchdog_thread;
static bool s_reset_requested;
static uint32_t s_reset_due_tick;
static UDSTpISOTpC_t s_uds_transport;
_Static_assert(UDS_SERVER_RECV_BUF_SIZE >= UDS_ISOTP_MTU,
               "UDS receive buffer must hold a complete ISO-TP PDU");
static CO_CANmodule_t s_can_module;
static isotp_stm32_t s_uds_can_port = {.module = &s_can_module};
static CANopenNodeSTM32 s_can_stm32;
static CO_CANrx_t s_can_rx_buffers[CAN_RX_BUFFER_COUNT];
static CO_CANtx_t s_can_tx_buffers[CAN_TX_BUFFER_COUNT];
static CO_CANtx_t *s_heartbeat_tx_buffer;
static CO_CANrxMsg_t s_can_rx_queue[CAN_RX_QUEUE_CAPACITY];
static volatile uint8_t s_can_rx_head;
static volatile uint8_t s_can_rx_tail;

/* USER CODE END PV */

/* Private function prototypes -----------------------------------------------*/
void SystemClock_Config(void);
/* USER CODE BEGIN PFP */

/* USER CODE END PFP */

/* Private user code ---------------------------------------------------------*/
/* USER CODE BEGIN 0 */
static uint32_t ReadResetReason(void)
{
    return READ_BIT(RCC->CSR, RESET_REASON_MASK);
}

static void ReceiveUdsCanFrame(void *object, void *message)
{
    uint8_t next_head;

    (void)object;

    if ((message == NULL) ||
        (CO_CANrxMsg_readIdent(message) != CAN_ID_UDS_REQUEST))
    {
        return;
    }

    if ((CO_CANrxMsg_readDLC(message) == 0U) ||
        (CO_CANrxMsg_readDLC(message) >
         sizeof(((CO_CANrxMsg_t *)message)->data)))
    {
        return;
    }

    next_head = (uint8_t)((s_can_rx_head + 1U) % CAN_RX_QUEUE_CAPACITY);
    if (next_head == s_can_rx_tail)
    {
        return;
    }

    s_can_rx_queue[s_can_rx_head] = *(CO_CANrxMsg_t *)message;
    s_can_rx_head = next_head;
}

static void PollUdsCanFrames(void)
{
    while (s_can_rx_head != s_can_rx_tail)
    {
        CO_CANrxMsg_t message;
        uint32_t primask = __get_PRIMASK();

        __disable_irq();
        message = s_can_rx_queue[s_can_rx_tail];
        s_can_rx_tail =
            (uint8_t)((s_can_rx_tail + 1U) % CAN_RX_QUEUE_CAPACITY);
        __set_PRIMASK(primask);
        /* Keep the pending PDU intact while still accepting response FCs. */
        if ((s_uds_transport.phys_link.receive_status !=
             ISOTP_RECEIVE_STATUS_FULL) ||
            ((message.data[0] >> 4) == ISOTP_PCI_TYPE_FLOW_CONTROL_FRAME))
        {
            isotp_on_can_message(&s_uds_transport.phys_link,
                                 message.data, message.dlc);
        }
    }
}

static bool ResetCommunication(void)
{
    CO_CANtx_t *isotp_tx_buffer;
    bool success;
    uint32_t primask = __get_PRIMASK();

    __disable_irq();
    s_can_module.CANnormal = false;
    CO_CANmodule_disable(&s_can_module);
    s_heartbeat_tx_buffer = NULL;
    s_uds_can_port.tx_buffer = NULL;
    memset(&s_uds_transport, 0, sizeof(s_uds_transport));
    s_can_rx_head = 0U;
    s_can_rx_tail = 0U;
    success = CO_CANmodule_init(&s_can_module,
                                 &s_can_stm32,
                                 s_can_rx_buffers,
                                 CAN_RX_BUFFER_COUNT,
                                 s_can_tx_buffers,
                                 CAN_TX_BUFFER_COUNT,
                                 CAN_BIT_RATE_KBIT) == CO_ERROR_NO;
    if (success)
    {
        UDS_Init(&s_uds_transport.hdl);
        success = CO_CANrxBufferInit(&s_can_module,
                                     CAN_RX_UDS_INDEX,
                                     CAN_ID_UDS_REQUEST,
                                     0x07FFU,
                                     false,
                                     NULL,
                                     ReceiveUdsCanFrame) == CO_ERROR_NO;
        if (success)
        {
            isotp_tx_buffer = CO_CANtxBufferInit(&s_can_module,
                                                 CAN_TX_UDS_INDEX,
                                                 CAN_ID_UDS_RESPONSE,
                                                 false,
                                                 8U,
                                                 false);
            s_heartbeat_tx_buffer = CO_CANtxBufferInit(
                &s_can_module,
                CAN_TX_HEARTBEAT_INDEX,
                CAN_ID_HEARTBEAT,
                false,
                1U,
                false);
            success = (isotp_tx_buffer != NULL) &&
                      (s_heartbeat_tx_buffer != NULL);
        }
        if (success)
        {
            success = UDSServerTpISOTpCInit(
                &s_uds_transport, CAN_ID_UDS_REQUEST,
                CAN_ID_UDS_RESPONSE, UDS_TP_NOOP_ADDR) == UDS_OK;
            s_uds_can_port.tx_buffer = isotp_tx_buffer;
            s_uds_transport.phys_link.user_send_can_arg = &s_uds_can_port;
        }
    }
    if (success)
    {
        CO_CANsetNormalMode(&s_can_module);
        success = s_can_module.CANnormal;
    }
    __set_PRIMASK(primask);
    return success;
}

static void RequestReset(void)
{
    s_reset_requested = true;
    s_reset_due_tick = HAL_GetTick() + RESET_RESPONSE_DELAY_MS;
}

static void PollReset(void)
{
    if (s_reset_requested &&
        ((int32_t)(HAL_GetTick() - s_reset_due_tick) >= 0))
    {
        NVIC_SystemReset();
    }
}

static void SendHeartbeat(void)
{
    if ((s_heartbeat_tx_buffer == NULL) ||
        s_heartbeat_tx_buffer->bufferFull)
    {
        return;
    }

    s_heartbeat_tx_buffer->data[0] = CAN_HEARTBEAT_STATE_ALIVE;
    (void)CO_CANsend(&s_can_module, s_heartbeat_tx_buffer);
}

static void HeartbeatThreadEntry(void *parameter)
{
    (void)parameter;

    while (1)
    {
        SendHeartbeat();
        (void)rt_thread_mdelay(CAN_HEARTBEAT_PERIOD_MS);
    }
}

static void OtaThreadEntry(void *parameter)
{
    (void)parameter;

    uint8_t *const record = (uint8_t *)fw_update;
    {
        EE_Status rc = EE_WRITE_ERROR;
        if (HAL_FLASH_Unlock() == HAL_OK) {
            rc = EE_Init(EE_FORCED_ERASE);
            if (HAL_FLASH_Lock() != HAL_OK) rc = EE_WRITE_ERROR;
        }
        if (rc == EE_OK)
            rc = EE_ReadVariable96bits(FW_UPDATE_VADDR, fw_update);
        memset(&record[FW_OFF_RESERVED], 0, 8U);

        const uint8_t s = record[FW_OFF_STATE], r = record[FW_OFF_RESULT];
        const bool initial = s == FW_IDLE && r == FW_INITIAL &&
                             record[FW_OFF_SLOT] == UINT8_MAX;
        const bool active = s >= FW_DOWNLOADING && s <= FW_UPDATING && r == FW_INITIAL;
        const bool done = s == FW_IDLE &&
            (r == FW_SUCCESS || r == FW_NO_FLASH || r == FW_LOST ||
             r == FW_INTEGRITY || r == FW_UNSUPPORTED || r == FW_FAILED);
        if (rc != EE_OK || record[FW_OFF_FORMAT] != FW_FORMAT ||
            !(initial || (record[FW_OFF_SLOT] < 2U && (active || done))))
            record[FW_OFF_FORMAT] = 0U;
    }

    if (record[FW_OFF_FORMAT] == FW_FORMAT && record[FW_OFF_STATE] != FW_IDLE) {
        if (record[FW_OFF_STATE] != FW_UPDATING || record[FW_OFF_SLOT] != BOOT_ACTIVE_SLOT) {
            record[FW_OFF_FORMAT] = 0U;
        } else {
            const struct flash_area *fa;
            uint8_t field[BOOT_IMAGE_CONFIRM_FIELD_SIZE];
            int id = flash_area_id_from_multi_image_slot(0, BOOT_ACTIVE_SLOT);
            bool confirmed = false;
            if (id >= 0 && flash_area_open((uint8_t)id, &fa) == 0) {
                confirmed = flash_area_read(fa, BOOT_IMAGE_CONFIRM_OFFSET,
                                            field, sizeof field) == 0 &&
                            field[0] == BOOT_IMAGE_CONFIRM_FLAG_SET &&
                            flash_area_buffer_erased(field + 1, sizeof field - 1U);
                flash_area_close(fa);
            }
            if (confirmed) {
                record[FW_OFF_STATE] = FW_IDLE;
                record[FW_OFF_RESULT] = FW_SUCCESS;
                if (FirmwareUpdate_Write() != EE_OK)
                    record[FW_OFF_FORMAT] = 0U;
            } else {
                record[FW_OFF_FORMAT] = 0U;
            }
        }
    }

    while (1)
    {
        uint32_t now = HAL_GetTick();

        PollUdsCanFrames();
        UDS_Poll(now);
        Download_Poll();
        if (UDS_ConsumeAcceptedReset())
        {
            RequestReset();
        }
        PollReset();

        (void)rt_thread_mdelay(1);
    }
}

static void WatchdogThreadEntry(void *parameter)
{
    (void)parameter;

    while (1)
    {
        Watchdog_Feed();
        (void)rt_thread_mdelay(WATCHDOG_FEED_INTERVAL_MS);
    }
}

/* USER CODE END 0 */

/**
  * @brief  The application entry point.
  * @retval int
  */
int main(void)
{
  rt_err_t result = RT_EOK;
  uint32_t reset_reason = 0U;

  /* USER CODE BEGIN 1 */

  /* USER CODE END 1 */

  /* MCU Configuration--------------------------------------------------------*/

  /* RT-Thread Nano has already initialized HAL, clocks and the RTOS tick in
   * rt_hw_board_init(). This function executes as the RT-Thread main thread. */

  /* USER CODE BEGIN Init */
    reset_reason = ReadResetReason();
    if (*(volatile const uint16_t *)FLASHSIZE_BASE != CY_FLASH_SIZE / 1024U ||
        (FLASH->OPTR & FLASH_OPTR_SWAP_BANK) != 0U ||
        SCB->VTOR != CY_FLASH_BASE + CY_IMG_HDR_SIZE +
                     (BOOT_ACTIVE_SLOT == SLOT_A ? CY_BOOT_PRIMARY_1_OFFSET : CY_BOOT_SECONDARY_1_OFFSET))
        Error_Handler();

  /* USER CODE END Init */

  if (!SecurityAccess_EntropyInit())
  {
    Error_Handler();
  }

  /* USER CODE BEGIN SysInit */

  /* USER CODE END SysInit */

  /* Initialize all configured peripherals */
  MX_GPIO_Init();
  /* USER CODE BEGIN 2 */
    /* The bootloader armed the independent watchdog; feed it immediately and
     * keep feeding from a dedicated worker thread. */
    Watchdog_Feed();
    HAL_GPIO_WritePin(GPIOE, GPIO_PIN_0, GPIO_PIN_SET);
    s_can_stm32.CANHandle = FDCAN_Port_GetHandle();
    s_can_stm32.HWInitFunction = MX_FDCAN1_Init;
    if (!ResetCommunication())
    {
        Error_Handler();
    }
    SendHeartbeat();

    MX_USART1_UART_Init();
    if (reset_reason != 0U)
    {
        printf("reset flags=0x%08lX\r\n", (unsigned long)reset_reason);
    }

    /* Confirm the running image after startup checks have passed. */
    {
        const struct flash_area *fa;
        const int id = flash_area_id_from_multi_image_slot(0, BOOT_ACTIVE_SLOT);
        uint8_t field[BOOT_IMAGE_CONFIRM_FIELD_SIZE];
        if (flash_area_open((uint8_t)id, &fa) != 0 ||
            flash_area_read(fa, BOOT_IMAGE_CONFIRM_OFFSET, field, sizeof field) != 0)
        {
            Error_Handler();
        }
        if (flash_area_buffer_erased(field, sizeof field))
        {
            field[0] = BOOT_IMAGE_CONFIRM_FLAG_SET;
            if (flash_area_write(fa, BOOT_IMAGE_CONFIRM_OFFSET, field, sizeof field) != 0)
            {
                Error_Handler();
            }
        }
        else if (field[0] != BOOT_IMAGE_CONFIRM_FLAG_SET ||
                 !flash_area_buffer_erased(field + 1, sizeof field - 1U))
        {
            Error_Handler();
        }
        flash_area_close(fa);
    }

  /* USER CODE END 2 */

    result = rt_thread_init(&s_ota_thread,
                            "ota",
                            OtaThreadEntry,
                            RT_NULL,
                            s_ota_thread_stack,
                            sizeof(s_ota_thread_stack),
                            OTA_THREAD_PRIORITY,
                            THREAD_TIMESLICE);
    if (result != RT_EOK)
    {
        Error_Handler();
    }

    result = rt_thread_init(&s_heartbeat_thread,
                            "heartbeat",
                            HeartbeatThreadEntry,
                            RT_NULL,
                            s_heartbeat_thread_stack,
                            sizeof(s_heartbeat_thread_stack),
                            HEARTBEAT_THREAD_PRIORITY,
                            THREAD_TIMESLICE);
    if (result != RT_EOK)
    {
        (void)rt_thread_detach(&s_ota_thread);
        Error_Handler();
    }

    result = rt_thread_init(&s_watchdog_thread,
                            "wdog",
                           WatchdogThreadEntry,
                            RT_NULL,
                            s_watchdog_thread_stack,
                            sizeof(s_watchdog_thread_stack),
                            WATCHDOG_THREAD_PRIORITY,
                            THREAD_TIMESLICE);
    if (result != RT_EOK)
    {
        (void)rt_thread_detach(&s_ota_thread);
        (void)rt_thread_detach(&s_heartbeat_thread);
        Error_Handler();
    }

    /* Start the lower-priority threads before the UDS update thread. */
    result = rt_thread_startup(&s_heartbeat_thread);
    if (result != RT_EOK)
    {
        Error_Handler();
    }

    result = rt_thread_startup(&s_watchdog_thread);
    if (result != RT_EOK)
    {
        Error_Handler();
    }

    result = rt_thread_startup(&s_ota_thread);
    if (result != RT_EOK)
    {
        Error_Handler();
    }

    while (1)
    {
        /* The FDCAN controller recovers from bus-off automatically; this
         * main-loop task only polls the PSR register to keep the classified
         * error status fresh (mirrors CANopenNode CO_CANmodule_process). */
        CO_CANmodule_process(&s_can_module);
        (void)rt_thread_mdelay(1);
    }
}

/**
  * @brief System Clock Configuration
  * @retval None
  */
void SystemClock_Config(void)
{
  RCC_OscInitTypeDef RCC_OscInitStruct = {0};
  RCC_ClkInitTypeDef RCC_ClkInitStruct = {0};

  /** Configure the main internal regulator output voltage
  */
  if (HAL_PWREx_ControlVoltageScaling(PWR_REGULATOR_VOLTAGE_SCALE1) != HAL_OK)
  {
    Error_Handler();
  }

  /** Initializes the CPU, AHB and APB buses clocks
  */
  RCC_OscInitStruct.OscillatorType = RCC_OSCILLATORTYPE_HSE | RCC_OSCILLATORTYPE_HSI48;
  RCC_OscInitStruct.HSEState = RCC_HSE_ON;
  RCC_OscInitStruct.HSI48State = RCC_HSI48_ON;
  RCC_OscInitStruct.PLL.PLLState = RCC_PLL_ON;
  RCC_OscInitStruct.PLL.PLLSource = RCC_PLLSOURCE_HSE;
  RCC_OscInitStruct.PLL.PLLMBOOST = RCC_PLLMBOOST_DIV1;
  RCC_OscInitStruct.PLL.PLLM = 2;
  RCC_OscInitStruct.PLL.PLLN = 40;
  RCC_OscInitStruct.PLL.PLLP = 2;
  RCC_OscInitStruct.PLL.PLLQ = 2;
  RCC_OscInitStruct.PLL.PLLR = 2;
  RCC_OscInitStruct.PLL.PLLRGE = RCC_PLLVCIRANGE_1;
  RCC_OscInitStruct.PLL.PLLFRACN = 0;
  if (HAL_RCC_OscConfig(&RCC_OscInitStruct) != HAL_OK)
  {
    Error_Handler();
  }

  /** Initializes the CPU, AHB and APB buses clocks
  */
  RCC_ClkInitStruct.ClockType = RCC_CLOCKTYPE_HCLK|RCC_CLOCKTYPE_SYSCLK
                              |RCC_CLOCKTYPE_PCLK1|RCC_CLOCKTYPE_PCLK2
                              |RCC_CLOCKTYPE_PCLK3;
  RCC_ClkInitStruct.SYSCLKSource = RCC_SYSCLKSOURCE_PLLCLK;
  RCC_ClkInitStruct.AHBCLKDivider = RCC_SYSCLK_DIV1;
  RCC_ClkInitStruct.APB1CLKDivider = RCC_HCLK_DIV1;
  RCC_ClkInitStruct.APB2CLKDivider = RCC_HCLK_DIV1;
  RCC_ClkInitStruct.APB3CLKDivider = RCC_HCLK_DIV1;

  if (HAL_RCC_ClockConfig(&RCC_ClkInitStruct, FLASH_LATENCY_4) != HAL_OK)
  {
    Error_Handler();
  }
}

/* USER CODE BEGIN 4 */

/* USER CODE END 4 */

/**
  * @brief  Period elapsed callback in non blocking mode
  * @note   This function is called  when TIM1 interrupt took place, inside
  * HAL_TIM_IRQHandler(). It makes a direct call to HAL_IncTick() to increment
  * a global variable "uwTick" used as application time base.
  * @param  htim : TIM handle
  * @retval None
  */
void HAL_TIM_PeriodElapsedCallback(TIM_HandleTypeDef *htim)
{
  /* USER CODE BEGIN Callback 0 */

  /* USER CODE END Callback 0 */
  if (htim->Instance == TIM1)
  {
    HAL_IncTick();
  }
  /* USER CODE BEGIN Callback 1 */

  /* USER CODE END Callback 1 */
}
/**
  * @brief  This function is executed in case of error occurrence.
  * @retval None
  */
void Error_Handler(void)
{
  /* USER CODE BEGIN Error_Handler_Debug */
  __disable_irq();

  /*
   * Fatal initialization failure handling.
   * Reason: A fatal hardware initialization failure must not return to callers.
   * Safety: Interrupts are disabled before entering this terminal fail-safe state.
   */
  for (;;)
  {
  }
  /* USER CODE END Error_Handler_Debug */
}
#ifdef USE_FULL_ASSERT
/**
  * @brief  Reports the name of the source file and the source line number
  *         where the assert_param error has occurred.
  * @param  file: pointer to the source file name
  * @param  line: assert_param error line source number
  * @retval None
  */
void assert_failed(uint8_t *file, uint32_t line)
{
  /* USER CODE BEGIN 6 */
  /* User can add his own implementation to report the file name and line number,
     ex: printf("Wrong parameters value: file %s on line %d\r\n", file, line) */
  /* USER CODE END 6 */
}
#endif /* USE_FULL_ASSERT */
