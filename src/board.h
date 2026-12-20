// Yuna board file (rev 4.x boards): STM32H743ZIT6 (LQFP-144), pin map as routed on the board.
#pragma once
#include "stm32h7xx_hal.h"

#define YUNA_FW_NAME    "yuna_voice"
#ifndef YUNA_FW_VERSION                 // (bench test builds override it: make EXTRA_DEFS=-DYUNA_FW_VERSION=901)
#define YUNA_FW_VERSION 1000  // major*1000 + minor*100 + patch: 1000 = 1.0.0, the first shipping release
#endif

// ── Clock: Y1 = packaged 25 MHz oscillator into PH0, HSE *bypass* (PH1 n/c) ──
#define BOARD_HSE_HZ    25000000UL

// ── LCD: Waveshare 1.54" ST7789 on J10, SPI1 (AF5) + 4 GPIO ──
#define LCD_SCK_PORT  GPIOB
#define LCD_SCK_PIN   GPIO_PIN_3   // pin 133, LCD_CLK_D -> R75 33R
#define LCD_MOSI_PORT GPIOB
#define LCD_MOSI_PIN  GPIO_PIN_5   // pin 135, LCD_DIN_D -> R76 33R
#define LCD_CS_PORT   GPIOB
#define LCD_CS_PIN    GPIO_PIN_4   // pin 134
#define LCD_DC_PORT   GPIOB
#define LCD_DC_PIN    GPIO_PIN_6   // pin 136
#define LCD_RST_PORT  GPIOE
#define LCD_RST_PIN   GPIO_PIN_1   // pin 142
#define LCD_BL_PORT   GPIOB
#define LCD_BL_PIN    GPIO_PIN_8   // pin 139

// ── microSD on J12: SDMMC1 4-bit (AF12), card detect on PD3 (47k external pull-up) ──
//    PC8..PC11 = D0..D3, PC12 = SD_CLK_D -> R77 33R, PD2 = CMD
#define SD_CD_PORT    GPIOD
#define SD_CD_PIN     GPIO_PIN_3

// ── DAC: PCM5102A (hardware mode, SCK strapped -> PLL from BCK), SAI1 block A (AF6) ──
//    PE4 = FS (LRCK), PE5 = SCK (BCK), PE6 = SD (DIN); XSMT on PD7 (10k pull-down = muted)
#define DAC_XSMT_PORT GPIOD
#define DAC_XSMT_PIN  GPIO_PIN_7

// ── Analog in: CV/knob summers x4 + V/oct, all on ADC1 ──
//    PA5 = ADC12_INP19, PA6 = ADC12_INP3, PF11 = ADC1_INP2, PC4 = ADC12_INP4, PC5 = ADC12_INP8
#define ADC_NCH 5

// ── Logic in from U8 (CD40106): gate and clock ──
#define GATE_PORT GPIOD
#define GATE_PIN  GPIO_PIN_0
#define CLK_PORT  GPIOD
#define CLK_PIN   GPIO_PIN_1

// ── Jack detect x8: PG9..PG15 = JACK_DET_1..7, PB9 = JACK_DET_8 ──
//    Detect chain (unchanged from earlier revisions): 2.2M pull-up to +3V3A, 100k series, 10n to GND.
//    Unplugged = tip network pulls it LOW; plugged = HIGH. Internal pulls must be OFF
//    (an internal ~40k pull would swamp the 2.2M and read "plugged" forever).
#define JACK_NO_PULL  GPIO_NOPULL

// ── Panel switches + SHH LED ──
#define SHH_SW_PORT   GPIOD
#define SHH_SW_PIN    GPIO_PIN_4   // momentary to GND -> pull-up
#define CHATPERF_PORT GPIOD
#define CHATPERF_PIN  GPIO_PIN_5   // toggle to GND -> pull-up
#define SHH_LED_PORT  GPIOD
#define SHH_LED_PIN   GPIO_PIN_6   // SHH_DRV, high = LED on

// ── Accelerometer U15 LIS3DH: I2C2 PF0 = SDA, PF1 = SCL (AF4), INT1 -> PF2. SA0 low -> 0x18 ──
#define ACC_INT_PORT  GPIOF
#define ACC_INT_PIN   GPIO_PIN_2
#define ACC_ADDR      (0x18 << 1)

// ── Character bus: FDCAN2 PB12 = RX, PB13 = TX (AF9) -> U16 TCAN1042 (STB hard low) ──

// ── USB-C J11: OTG_FS PA11 = DM, PA12 = DP (AF10). VBUS is NOT on an MCU pin -> no VBUS sensing.
//    Rev 4.4: USB alone powers the digital side (LM66100 ideal-diode OR with the 5 V regulator); the analog section
//    (op-amps on +-12 V) needs the rack. controls.c rack_power_missing() spots USB-only power from the readings.

// ── ST ROM bootloader (AN2606, STM32H74x/75x): system memory vector table ──
#define SYSMEM_BOOT_ADDR 0x1FF09800UL
