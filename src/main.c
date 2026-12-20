// Yuna: a Eurorack voice module with a face. STM32H743, firmware entry point and main loop.
//
// What she does:
//   - sings on OUT: CHORD / PITCH / VOICE / VOWEL (+ their CV jacks through the attenuverters), V/OCT, GATE, CLOCK
//   - shows her face from clips on the microSD card: CHAT (idle, spoken lines with subtitles, glances, startles, a sleep
//     ladder), PERF (she sings and dances, in time with CLOCK), SHH (quiet)
//   - other screen modes: settings display, scope, off (hold SHH at power-on to choose)
//   - signed firmware updates from the card with automatic rollback; USB drive mode; the band bus (other modules)
// app.h lists which file does what.
//
// D-cache is on (the voice needs the speed). Every buffer a DMA reads is cleaned after the CPU writes it: the audio
// buffer after each fill (periph.c), and each 240x240 frame before the LCD's SPI DMA.
#include "app.h"

// The version, findable in the binary: tools/yuna_sign.py refuses to sign an image whose tag differs from the version it
// is told (an image signed as a newer version would otherwise install, change nothing, and be retried forever).
__attribute__((used)) static const struct { char tag[8]; uint32_t ver; } kFwVersionTag = {"YUNAFWV", YUNA_FW_VERSION};
char g_ver[16];

// ── reboot-to-DFU: a magic word in DTCM that survives NVIC_SystemReset ──
#define DFU_MAGIC 0xDF00B007u
static volatile uint32_t dfu_flag __attribute__((section(".noinit")));

static void maybe_jump_to_bootloader(void) {
  if (dfu_flag != DFU_MAGIC) return;
  dfu_flag = 0;
  __disable_irq();
  SysTick->CTRL = 0;
  for (int i = 0; i < 8; i++) { NVIC->ICER[i] = 0xFFFFFFFF; NVIC->ICPR[i] = 0xFFFFFFFF; }
  __enable_irq();
  uint32_t sp = *(volatile uint32_t*)SYSMEM_BOOT_ADDR;
  uint32_t pc = *(volatile uint32_t*)(SYSMEM_BOOT_ADDR + 4);
  SCB->VTOR = SYSMEM_BOOT_ADDR;
  __set_MSP(sp);
  ((void (*)(void))pc)();
  while (1) {}
}

void reboot_to_dfu(void) {
  dfu_flag = DFU_MAGIC;
  HAL_GPIO_WritePin(DAC_XSMT_PORT, DAC_XSMT_PIN, GPIO_PIN_RESET);   // mute the DAC first: no pop
  HAL_Delay(50);
  SCB_DisableDCache();
  NVIC_SystemReset();
}

void OTG_FS_IRQHandler(void) { tusb_int_handler(0, true); }
uint32_t tusb_time_millis_api(void) { return HAL_GetTick(); }

int main(void) {
  maybe_jump_to_bootloader();
  SCB_EnableICache();
  SCB_EnableDCache();
  HAL_Init();
  // the update bookkeeping comes before anything a new firmware could get wrong, so even a firmware that
  // crashes in its clock or GPIO set-up counts its boots and is rolled back.
  settings_load();   // also: saved screen mode
  update_boot(YUNA_FW_VERSION);                   // new firmware on trial? failed too often -> rolls back (resets)
  clock_init();
  SystemCoreClockUpdate();

  __HAL_RCC_GPIOA_CLK_ENABLE(); __HAL_RCC_GPIOB_CLK_ENABLE(); __HAL_RCC_GPIOC_CLK_ENABLE();
  __HAL_RCC_GPIOD_CLK_ENABLE(); __HAL_RCC_GPIOE_CLK_ENABLE(); __HAL_RCC_GPIOF_CLK_ENABLE();
  __HAL_RCC_GPIOG_CLK_ENABLE(); __HAL_RCC_GPIOH_CLK_ENABLE();

  __HAL_RCC_D2SRAM1_CLK_ENABLE(); __HAL_RCC_D2SRAM2_CLK_ENABLE(); __HAL_RCC_D2SRAM3_CLK_ENABLE();
  inputs_init();                                  // also: DAC muted (XSMT low), SHH LED off
  yupd_ver_str(*(volatile const uint32_t*)&kFwVersionTag.ver, g_ver);   // (the read keeps the tag in the image)
  msc_set_enabled(!settings_drive_off());
  scr_mode = settings_screen();

  // USB first
  GPIO_InitTypeDef g = {0};
  g.Pin = GPIO_PIN_11 | GPIO_PIN_12; g.Mode = GPIO_MODE_AF_PP; g.Pull = GPIO_NOPULL;
  g.Speed = GPIO_SPEED_FREQ_HIGH; g.Alternate = GPIO_AF10_OTG2_FS;
  HAL_GPIO_Init(GPIOA, &g);
  HAL_PWREx_EnableUSBVoltageDetector();
  __HAL_RCC_USB2_OTG_FS_CLK_ENABLE();
  tud_configure_dwc2_t dcfg = CFG_TUD_CONFIGURE_DWC2_DEFAULT;
  dcfg.vbus_sensing = 0;
  tud_configure(0, TUD_CFGID_DWC2, &dcfg);
  tusb_rhport_init_t rh = {.role = TUSB_ROLE_DEVICE, .speed = TUSB_SPEED_FULL};
  tusb_init(0, &rh);
  HAL_NVIC_SetPriority(OTG_FS_IRQn, 5, 0);

  adc_init();
  acc_init_test();                                // LIS3DH on I2C2 (startle); fine if absent
  bus_init(YUNA_FW_VERSION);   // band bus (FDCAN2); fine with nothing connected
  controls_poll();                                // real knob values before the first audio block
  voice_init(48000.0f);
  inputs_poll();
  boot_hold = st.shh;   // SHH held at power-on = step the screen mode
  panel_logic();
  audio_init();                                   // starts SAI DMA -> voice_process(), then unmutes the DAC

  // LCD: the replacement Waveshare module needs ~0.7 s after power-on before its reset (bring-up v5)
  { uint32_t t0 = HAL_GetTick(); while (HAL_GetTick() - t0 < 700) { usb_poll(); panel_logic(); } }
  lcd_init();
  lcd_dma_init();
  lcd_fill(C_BLACK); lcd_flush();
  // power-on mode choice. The first step happens at once; keep holding and it steps again every 1.5 s.
  uint32_t splash_until = 0;
  if (boot_hold) {
    uint8_t m = (uint8_t)((settings_screen() + 1) % SCR_N);
    uint32_t t_step = HAL_GetTick(), rel_t = 0;
    splash_show(m, true);
    while (1) {
      usb_poll(); panel_logic();
      const uint32_t now = HAL_GetTick();
      if (st.shh) { rel_t = 0; if (now - t_step >= 1500) { m = (uint8_t)((m + 1) % SCR_N); t_step = now; splash_show(m, true); } }
      else if (!rel_t) rel_t = now | 1u;
      else if (now - rel_t >= 50) break;                       // released (and stayed released 50 ms)
    }
    scr_mode = m;
    settings_save_screen(m);
    splash_show(m, false);
    splash_until = HAL_GetTick() + 2000;
    shh_last = false; boot_hold = false;                       // the release is swallowed: no mute, no glide
  }
  while (lcd_dma_busy()) {}                       // the splash is still going out of vb[0], which load_lines reuses
  card_mount();                                   // face clips, spoken lines, subtitles
  update_check(false);   // YUNA.UPD newer than this firmware -> install (resets)
  while (splash_until && (int32_t)(HAL_GetTick() - splash_until) < 0) { usb_poll(); panel_logic(); }
  screen_apply();                                 // Yuna: straight into BOOT (lean in), then the companion director

  uint32_t t_draw = 0;
#ifdef YUNA_TEST_CRASH                            // bench test of the rollback: this build faults 3 s after boot, every boot
  { const uint32_t t0 = HAL_GetTick(); while (HAL_GetTick() - t0 < 3000) { usb_poll(); panel_logic(); } }
  *(volatile uint32_t*)0xFFFFFFF0u = 0;           // bus fault -> HardFault -> (on trial) reset -> the 4th boot rolls back
#endif
  while (1) {
    usb_poll();
    panel_logic();
    const uint32_t now = HAL_GetTick();
    console_poll(now);                            // serial keys, status line once a second
    bus_poll(now);
    bus_status(now);
    update_trial_tick(now);
    values_update(now);
    if (usb_step(now)) continue;                  // a computer has the card: USB screen only, she still sings
    card_step(now);
    if (scr_mode == SCR_SUBS) label_track(now);
    if (video_on) video_step();
    else if (scr_mode == SCR_OFF) {}
    else if (dbg_page) { if (now - t_draw >= 250 || lcd_dirty_mode) { while (lcd_dma_busy()) {} t_draw = now; lcd_dirty_mode = false; draw(); } }
    else if (scr_mode == SCR_SCOPE) scope_step(now);
    else display_step(now);
  }
}

void SysTick_Handler(void) { HAL_IncTick(); }

void Error_Handler(void) {
  __disable_irq();
  RCC->AHB4ENR |= RCC_AHB4ENR_GPIODEN; (void)RCC->AHB4ENR;
  GPIOD->MODER = (GPIOD->MODER & ~(3u << (6 * 2))) | (1u << (6 * 2));
  while (1) { GPIOD->ODR ^= (1u << 6); for (volatile int i = 0; i < 2000000; i++) {} }
}
void HardFault_Handler(void) {
  if (settings_fault_recover()) NVIC_SystemReset();   // a half-written settings record (power cut): wipe, restart
  if (update_fault_reset()) NVIC_SystemReset();   // new firmware on trial crashed: restart (counts a try)
  Error_Handler();
}
void assert_failed(uint8_t* file, uint32_t line) { (void)file; (void)line; }
