/*==================================================================================================
 * Project : RTD AUTOSAR 4.7
 * Platform : CORTEXM
 * Peripheral : S32K14X
 * Dependencies : none
 *
 * Autosar Version : 4.7.0
 * Autosar Revision : ASR_REL_4_7_REV_0000
 * Autosar Conf.Variant :
 * SW Version : 3.0.0
 * Build Version : S32K1_RTD_3_0_0_QLP04_D2509_ASR_REL_4_7_REV_0000_20250930
 *
 * Copyright 2020-2026 NXP
 *
 *   Application: Read Analog Potentiometer and Send UART Messages
 *
 *   NXP Proprietary. This software is owned or controlled by NXP and may only be
 *   used strictly in accordance with the applicable license terms.  By expressly
 *   accepting such terms or by downloading, installing, activating and/or otherwise
 *   using the software, you are agreeing that you have read, and that you agree to
 *   comply with and are bound by, such license terms.  If you do not agree to be
 *   bound by the applicable license terms, then you may not retain, install,
 *   activate or otherwise use the software.
 ==================================================================================================*/

/**
*   @file main.c
*
*   @addtogroup main_module main module documentation
*   @{
*/

/*==================================================================================================
*                                        INCLUDE FILES
==================================================================================================*/
#include "Mcal.h"
#include "Clock_Ip.h"
#include "Port_Ci_Port_Ip.h"
#include "OsIf.h"
#include "Flexio_Mcl_Ip.h"
#include "Flexio_I2c_Ip.h"
#include "Lpuart_Uart_Ip.h"
#include "Lpi2c_Ip.h"
#include "Adc_Ip.h"
#include "IntCtrl_Ip.h"
#include "board_gpio.h"
#include <stdbool.h>
#include <string.h>
#include "ssd1306.h"

/*==================================================================================================
*                                     DEFINES
==================================================================================================*/
#define OLED_FLEXIO_INSTANCE    0U
#define OLED_FLEXIO_CHANNEL     0U
#define UART_INSTANCE           1U

/* ADC hardware unit used to sample the POT Click analog output. */
#define ADCHWUNIT_0_VS_0_INSTANCE 0u

/* Update intervals */
#define DISPLAY_UPDATE_INTERVAL 200U    /* Refresh the OLED value every 200 ms */
#define UART_SEND_INTERVAL      1000U   /* Report potentiometer value over UART every 1 second */

#define UART_MESSAGE_DELAY      100U    /* Delay between UART messages (ms) */

/*==================================================================================================
*                                      GLOBAL VARIABLES
==================================================================================================*/
volatile int exit_code = 0;

volatile boolean notif_triggered = FALSE;
volatile uint16 data = 0U;

/*==================================================================================================
*                                      LOCAL FUNCTIONS
==================================================================================================*/

static void Delay(uint32 ms)
{
    uint32 cur = OsIf_GetCounter(OSIF_COUNTER_SYSTEM);
    uint32 elapsed = 0U;
    uint32 timeout = OsIf_MicrosToTicks(ms * 1000U, OSIF_COUNTER_SYSTEM);

    while (elapsed < timeout) {
        elapsed += OsIf_GetElapsed(&cur, OSIF_COUNTER_SYSTEM);
    }
}

static void UART_SendString(const char* str)
{
    uint32 len = 0;
    const char* p = str;

    while (*p != '\0')
    {
        len++;
        p++;
    }

    if (len > 0)
    {
        Lpuart_Uart_Ip_SyncSend(UART_INSTANCE, (const uint8*)str, len, 1000000U);
    }
}

static void UART_SendStringWithDelay(const char* str)
{
    UART_SendString(str);
    Delay(UART_MESSAGE_DELAY);
}

static void IntToString(sint16 value, char* buffer)
{
    uint8 idx = 0;
    sint16 temp = value;
    uint8 digits[6];
    uint8 digitCount = 0;

    if (value < 0)
    {
        buffer[idx++] = '-';
        temp = -value;
    }

    if (temp == 0)
    {
        buffer[idx++] = '0';
    }
    else
    {
        while (temp > 0)
        {
            digits[digitCount++] = (uint8)(temp % 10);
            temp /= 10;
        }

        while (digitCount > 0)
        {
            buffer[idx++] = '0' + digits[--digitCount];
        }
    }

    buffer[idx] = '\0';
}

static void OLED_PeripheralInit(void)
{
    Flexio_Mcl_Ip_InitDevice(&Flexio_Ip_xFlexioInit);
    Flexio_I2c_Ip_MasterInit(OLED_FLEXIO_INSTANCE, OLED_FLEXIO_CHANNEL, &Flexio_I2cMasterChannel0);
    SSD1306_Init();
}

/*!
 * @brief Draw a string horizontally centered in the visible viewport.
 *
 * The built-in font advances 6 px per character at size 1, so each character
 * occupies 6 * size pixels of horizontal space. The visible area is
 * SCREEN_WIDTH pixels wide.
 */
static void OLED_DrawCentered(int y, const char* str, uint8 size)
{
    int len = (int)strlen(str);
    int width = len * 6 * (int)size;
    int x = (SCREEN_WIDTH - width) / 2;

    if (x < 0)
    {
        x = 0;
    }

    SSD1306_DrawString(x, y, str, size, true);
}

static void OLED_ShowStartupScreen(void)
{
    SSD1306_ClearBuffer();
    OLED_DrawCentered(2,  "FRDM-A-S32K144", 1);
    OLED_DrawCentered(13, "POT Click", 1);
    SSD1306_DrawLine(0, 23, SCREEN_WIDTH - 1, 23, true);
    OLED_DrawCentered(28, "Initializing", 1);
    SSD1306_UpdateScreen();
    Delay(2000U);
}

static void OLED_UpdateDisplay(uint16 potValue)
{
    char valueStr[8];

    SSD1306_ClearBuffer();

    /* Header label, centered near the top. */
    OLED_DrawCentered(4, "ADC Value:", 1);

    /* Show the raw potentiometer value centered, size 2 so it fits the 39 px height. */
    IntToString((sint16)potValue, valueStr);
    OLED_DrawCentered(20, valueStr, 2);

    SSD1306_UpdateScreen();
}

void AdcConversionCompleteNotif(const uint8 ControlChanIdx)
{
    notif_triggered = TRUE;
    data = Adc_Ip_GetConvData(ADCHWUNIT_0_VS_0_INSTANCE, ControlChanIdx);
}

/*!
 * @brief Trigger one ADC conversion on the potentiometer channel and return the result.
 *
 * @return the 12-bit ADC sample read from the POT Click analog output.
 */
static uint16 Pot_ReadValue(void)
{
    Adc_Ip_StartConversion(ADCHWUNIT_0_VS_0_INSTANCE, ADC_IP_INPUTCHAN_EXT12, TRUE);

    /* Wait for the conversion complete notification. */
    while (notif_triggered != TRUE);
    notif_triggered = FALSE;

    return data;
}

/*!
 * @brief UART activity indicator on the blue LED (heartbeat per sample).
 *
 * Active-high: write 1 = on, write 0 = off.
 */
static void BlinkBlueLed(void)
{
    Board_Gpio_WritePin(LED_BLUE_PORT, LED_BLUE_PIN, 1U);
    Delay(30U);
    Board_Gpio_WritePin(LED_BLUE_PORT, LED_BLUE_PIN, 0U);
}

/*==================================================================================================
*                                          MAIN
==================================================================================================*/

int main(void)
{
    uint16 potValue = 0U;

    uint32 prevCounter = 0U;
    uint32 displayElapsed = 0U;
    uint32 uartElapsed = 0U;
    uint32 delta = 0U;
    uint32 displayTicks = 0U;
    uint32 uartTicks = 0U;
    boolean blinkEnabled = TRUE;
    boolean sw3Idle = FALSE;
    boolean sw3State = FALSE;
    boolean sw3Prev = FALSE;

    /* Initialize system clocks */
    Clock_Ip_Init(&Clock_Ip_aClockConfig[0]);

    /* Initialize OS interface for timing */
    OsIf_Init(NULL_PTR);

    /* Initialize GPIO pins */
    Port_Ci_Port_Ip_Init(NUM_OF_CONFIGURED_PINS_PortContainer_0_BOARD_InitPeripherals,
                         g_pin_mux_InitConfigArr_PortContainer_0_BOARD_InitPeripherals);

    /* Initialize UART */
    Lpuart_Uart_Ip_Init(UART_INSTANCE, &Lpuart_Uart_Ip_xHwConfigPB_1);

    /* Initialize and calibrate ADC */
    Adc_Ip_StatusType adcStatus;
    Adc_Ip_Init(ADCHWUNIT_0_VS_0_INSTANCE, &AdcHwUnit_0);

    IntCtrl_Ip_InstallHandler(ADC0_IRQn, Adc_0_Isr, NULL_PTR);
    IntCtrl_Ip_EnableIrq(ADC0_IRQn);

    adcStatus = Adc_Ip_DoCalibration(ADCHWUNIT_0_VS_0_INSTANCE);
    while (adcStatus != ADC_IP_STATUS_SUCCESS)
    {
        adcStatus = Adc_Ip_DoCalibration(ADCHWUNIT_0_VS_0_INSTANCE);
    }

    /* Send startup message */
    Delay(500U);
    UART_SendStringWithDelay("\r\n\r\n");
    UART_SendStringWithDelay("========================================\r\n");
    UART_SendStringWithDelay("  FRDM-A-S32K144 POT CLICK DEMO\r\n");
    UART_SendStringWithDelay("========================================\r\n");
    UART_SendStringWithDelay("  Platform: NXP S32K144\r\n");
    UART_SendStringWithDelay("  Input: POT Click (ADC)\r\n");
    UART_SendStringWithDelay("  Display: SSD1306 OLED\r\n");
    UART_SendStringWithDelay("========================================\r\n");
    UART_SendStringWithDelay("\r\n");
    UART_SendStringWithDelay("Initializing peripherals...\r\n");

    /* Initialize OLED display */
    UART_SendStringWithDelay("  - Initializing SSD1306 OLED display...\r\n");
    OLED_PeripheralInit();
    UART_SendStringWithDelay("  [OK] OLED display initialized\r\n");
    OLED_ShowStartupScreen();

    /* Initial potentiometer reading */
    UART_SendStringWithDelay("Reading initial potentiometer value...\r\n");
    potValue = Pot_ReadValue();
    OLED_UpdateDisplay(potValue);

    UART_SendStringWithDelay("System ready. Entering main loop...\r\n");
    UART_SendStringWithDelay("Potentiometer value will be reported every second.\r\n");
    UART_SendStringWithDelay("\r\n");

    /* The system counter is a short (24-bit) timer that wraps quickly, so
       accumulate elapsed ticks instead of comparing raw timestamps. */
    displayTicks = OsIf_MicrosToTicks(DISPLAY_UPDATE_INTERVAL * 1000U, OSIF_COUNTER_SYSTEM);
    uartTicks = OsIf_MicrosToTicks(UART_SEND_INTERVAL * 1000U, OSIF_COUNTER_SYSTEM);
    prevCounter = OsIf_GetCounter(OSIF_COUNTER_SYSTEM);

    /* Remember the SW3 idle level (button released) so polarity does not matter. */
    sw3Idle = (Board_Gpio_ReadPin(SW3_PORT, SW3_PIN) != 0U) ? TRUE : FALSE;
    sw3Prev = sw3Idle;

    /* Main loop */
    for(;;)
    {
        delta = OsIf_GetElapsed(&prevCounter, OSIF_COUNTER_SYSTEM);
        displayElapsed += delta;
        uartElapsed += delta;

        /* Continuously sample the potentiometer */
        potValue = Pot_ReadValue();

        /* Periodic display update */
        if (displayElapsed >= displayTicks)
        {
            displayElapsed = 0U;
            OLED_UpdateDisplay(potValue);
        }

        /* Periodic UART report */
        if (uartElapsed >= uartTicks)
        {
            char valueStr[8];
            uartElapsed = 0U;

            UART_SendString(" ADC Pot value: ");
            IntToString((sint16)potValue, valueStr);
            UART_SendString(valueStr);
            UART_SendString("\r\n");
            /* Visual heartbeat on each sample. */
            if (blinkEnabled == TRUE)
            {
                BlinkBlueLed();
            }
        }

        /* SW3 toggles the blue LED blinking on each press (idle -> pressed transition). */
        sw3State = (Board_Gpio_ReadPin(SW3_PORT, SW3_PIN) != 0U) ? TRUE : FALSE;
        if ((sw3State != sw3Idle) && (sw3Prev == sw3Idle))
        {
            blinkEnabled = (blinkEnabled == TRUE) ? FALSE : TRUE;
        }
        sw3Prev = sw3State;

        if(exit_code != 0)
        {
            break;
        }
    }
    return exit_code;
}

/** @} */
