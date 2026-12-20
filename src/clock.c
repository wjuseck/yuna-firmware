// Clock tree.
//
//   SYSCLK 400 MHz (VOS1 — safe on every H743 silicon revision; 480 MHz/VOS0 comes later).
//   PLL1: 25 MHz HSE bypass /5 = 5 MHz * 160 = 800 MHz VCO -> P/2 = 400 (CPU), Q/8 = 100 MHz
//         (SPI1 LCD, SDMMC1, FDCAN2 kernel), R/2 = 400.
//   PLL3: /5 = 5 MHz * 39.3216 (fractional) = 196.608 MHz -> P/4 = 49.152 MHz = SAI1 (48 kHz * 1024).
//   USB:  HSI48, trimmed to the host's SOF by CRS (no dependence on Y1).
//   ADC:  per_ck = HSI 64 MHz.
//   HCLK 200 MHz, APB1/2/3/4 100 MHz.
//
// If Y1 does not start, everything above is rebuilt from HSI (64 MHz) and g_clock_on_hsi is set:
// bring-up continues, the status line and the LCD say "HSI", audio pitch is still right to ~1 %.
#include "board.h"
#include <stdbool.h>

bool g_clock_on_hsi = false;

static void pll_from(uint32_t src, RCC_OscInitTypeDef* o) {
  o->PLL.PLLState = RCC_PLL_ON;
  o->PLL.PLLSource = src;
  if (src == RCC_PLLSOURCE_HSE) { o->PLL.PLLM = 5; o->PLL.PLLRGE = RCC_PLL1VCIRANGE_2; } // 5 MHz
  else                          { o->PLL.PLLM = 8; o->PLL.PLLRGE = RCC_PLL1VCIRANGE_3; } // 8 MHz
  o->PLL.PLLN = (src == RCC_PLLSOURCE_HSE) ? 160 : 100;                                 // 800 MHz VCO
  o->PLL.PLLP = 2; o->PLL.PLLQ = 8; o->PLL.PLLR = 2;
  o->PLL.PLLVCOSEL = RCC_PLL1VCOWIDE;
  o->PLL.PLLFRACN = 0;
}

void Error_Handler(void);

void clock_init(void) {
  HAL_PWREx_ConfigSupply(PWR_LDO_SUPPLY);                 // VCAP1/2 = 2.2 uF -> internal LDO
  __HAL_PWR_VOLTAGESCALING_CONFIG(PWR_REGULATOR_VOLTAGE_SCALE1);
  while (!__HAL_PWR_GET_FLAG(PWR_FLAG_VOSRDY)) {}

  RCC_OscInitTypeDef o = {0};
  o.OscillatorType = RCC_OSCILLATORTYPE_HSE | RCC_OSCILLATORTYPE_HSI48 | RCC_OSCILLATORTYPE_HSI;
  o.HSEState = RCC_HSE_BYPASS;
  o.HSI48State = RCC_HSI48_ON;
  o.HSIState = RCC_HSI_DIV1;
  o.HSICalibrationValue = RCC_HSICALIBRATION_DEFAULT;
  pll_from(RCC_PLLSOURCE_HSE, &o);
  if (HAL_RCC_OscConfig(&o) != HAL_OK) {
    // Y1 missing / not oscillating: fall back to HSI so the rest of the board can still be tested.
    g_clock_on_hsi = true;
    RCC_OscInitTypeDef h = {0};
    h.OscillatorType = RCC_OSCILLATORTYPE_HSE | RCC_OSCILLATORTYPE_HSI48 | RCC_OSCILLATORTYPE_HSI;
    h.HSEState = RCC_HSE_OFF;
    h.HSI48State = RCC_HSI48_ON;
    h.HSIState = RCC_HSI_DIV1;
    h.HSICalibrationValue = RCC_HSICALIBRATION_DEFAULT;
    pll_from(RCC_PLLSOURCE_HSI, &h);
    if (HAL_RCC_OscConfig(&h) != HAL_OK) Error_Handler();
  }

  RCC_ClkInitTypeDef c = {0};
  c.ClockType = RCC_CLOCKTYPE_HCLK | RCC_CLOCKTYPE_SYSCLK | RCC_CLOCKTYPE_PCLK1 | RCC_CLOCKTYPE_PCLK2
              | RCC_CLOCKTYPE_D3PCLK1 | RCC_CLOCKTYPE_D1PCLK1;
  c.SYSCLKSource = RCC_SYSCLKSOURCE_PLLCLK;
  c.SYSCLKDivider = RCC_SYSCLK_DIV1;
  c.AHBCLKDivider = RCC_HCLK_DIV2;
  c.APB3CLKDivider = RCC_APB3_DIV2;
  c.APB1CLKDivider = RCC_APB1_DIV2;
  c.APB2CLKDivider = RCC_APB2_DIV2;
  c.APB4CLKDivider = RCC_APB4_DIV2;
  if (HAL_RCC_ClockConfig(&c, FLASH_LATENCY_2) != HAL_OK) Error_Handler();

  RCC_PeriphCLKInitTypeDef p = {0};
  p.PeriphClockSelection = RCC_PERIPHCLK_USB | RCC_PERIPHCLK_SAI1 | RCC_PERIPHCLK_ADC | RCC_PERIPHCLK_FDCAN
                         | RCC_PERIPHCLK_SPI123 | RCC_PERIPHCLK_SDMMC | RCC_PERIPHCLK_I2C123 | RCC_PERIPHCLK_CKPER;
  p.UsbClockSelection = RCC_USBCLKSOURCE_HSI48;
  p.Sai1ClockSelection = RCC_SAI1CLKSOURCE_PLL3;
  p.AdcClockSelection = RCC_ADCCLKSOURCE_CLKP;
  p.CkperClockSelection = RCC_CLKPSOURCE_HSI;
  p.FdcanClockSelection = RCC_FDCANCLKSOURCE_PLL;
  p.Spi123ClockSelection = RCC_SPI123CLKSOURCE_PLL;
  p.SdmmcClockSelection = RCC_SDMMCCLKSOURCE_PLL;
  p.I2c123ClockSelection = RCC_I2C123CLKSOURCE_D2PCLK1;
  if (!g_clock_on_hsi) { p.PLL3.PLL3M = 5; p.PLL3.PLL3N = 39; p.PLL3.PLL3FRACN = 2634; p.PLL3.PLL3RGE = RCC_PLL3VCIRANGE_2; }
  else                 { p.PLL3.PLL3M = 8; p.PLL3.PLL3N = 24; p.PLL3.PLL3FRACN = 4719; p.PLL3.PLL3RGE = RCC_PLL3VCIRANGE_3; }
  p.PLL3.PLL3P = 4; p.PLL3.PLL3Q = 4; p.PLL3.PLL3R = 4;
  p.PLL3.PLL3VCOSEL = RCC_PLL3VCOMEDIUM;
  if (HAL_RCCEx_PeriphCLKConfig(&p) != HAL_OK) Error_Handler();

  // USB on HSI48: let the CRS trim it against the host's 1 kHz SOF.
  __HAL_RCC_CRS_CLK_ENABLE();
  RCC_CRSInitTypeDef crs = {0};
  crs.Prescaler = RCC_CRS_SYNC_DIV1;
  crs.Source = RCC_CRS_SYNC_SOURCE_USB2;
  crs.Polarity = RCC_CRS_SYNC_POLARITY_RISING;
  crs.ReloadValue = __HAL_RCC_CRS_RELOADVALUE_CALCULATE(48000000, 1000);
  crs.ErrorLimitValue = RCC_CRS_ERRORLIMIT_DEFAULT;
  crs.HSI48CalibrationValue = RCC_CRS_HSI48CALIBRATION_DEFAULT;
  HAL_RCCEx_CRSConfig(&crs);
}
