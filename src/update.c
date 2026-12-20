// Yuna: firmware update from the card (YUNA.UPD) with a safe A/B swap and automatic rollback.
//
// The STM32H743 has two 1 MB flash banks. The running firmware lives in the bank mapped at 0x08000000; the other
// bank (mapped at 0x08100000) is free apart from its last sector (the settings log, settings.c).
//
//   1. YUNA.UPD is checked: header, product, board family, Ed25519 signature (ykey.h), version newer than ours and
//      not one that already failed, SHA-512 of the image, vector table.
//   2. The image is written into sectors 0-6 of the other bank and read back; its SHA-512 must match the signature.
//      A power cut here costs nothing: the running firmware was never touched.
//   3. The update state is saved (pending = new version) and the SWAP_BANK option byte is flipped, then a reset.
//      The new firmware now runs from 0x08000000; the old one waits in the other bank.
//   4. The new firmware boots "on trial": every boot counts a try. After 20 s of normal running it confirms itself.
//      If it faults (HardFault resets during a trial) or is power-cycled 3 times without confirming, the 4th boot
//      flips SWAP_BANK back: the old firmware returns and remembers the version that failed, so it is not retried.
//
// Downgrades are not possible from the card (version must be newer). DFU over USB-C (SW3) still works as before
// and is the recovery path for anything else.
#include "board.h"
#include "face.h"
#include "yupd.h"
#include "ykey.h"
#include "update.h"
#include "monocypher-ed25519.h"
#include <string.h>
#include <stdio.h>

void settings_upd_get(yupd_state_t* u);
bool settings_upd_save(const yupd_state_t* u);

#define NEW_BANK_ADDR 0x08100000u
#define SECTOR_BYTES  0x20000u
#define TRIAL_CONFIRM_MS 20000u

static bool s_trial = false;
static uint32_t s_trial_t0 = 0;
static yupd_boot_t s_boot = YBOOT_NORMAL;
static char s_msg[64] = "";

bool update_on_trial(void) { return s_trial; }
yupd_boot_t update_boot_result(void) { return s_boot; }
const char* update_message(void) { return s_msg; }

static bool swap_is_on(void) { return (FLASH->OPTSR_CUR & FLASH_OPTSR_SWAP_BANK_OPT) != 0; }

// Flip SWAP_BANK and reset. Returns only if the option bytes could not be programmed.
static bool flip_swap_and_reset(void) {
  FLASH_OBProgramInitTypeDef ob;
  memset(&ob, 0, sizeof ob);
  ob.OptionType = OPTIONBYTE_USER;
  ob.USERType = OB_USER_SWAP_BANK;
  ob.USERConfig = swap_is_on() ? OB_SWAP_BANK_DISABLE : OB_SWAP_BANK_ENABLE;
  HAL_FLASH_Unlock();
  HAL_FLASH_OB_Unlock();
  const bool ok = HAL_FLASHEx_OBProgram(&ob) == HAL_OK && HAL_FLASH_OB_Launch() == HAL_OK;
  HAL_FLASH_OB_Lock();
  HAL_FLASH_Lock();
  if (!ok) return false;
  SCB_CleanDCache();
  NVIC_SystemReset();
  return true;   // not reached
}

void update_boot(uint32_t running_version) {
  yupd_state_t cur, nx;
  settings_upd_get(&cur);
  s_boot = yupd_boot_decide(&cur, running_version, &nx);
  if (memcmp(&cur, &nx, sizeof cur)) settings_upd_save(&nx);
  char v[16];
  switch (s_boot) {
    case YBOOT_TRIAL:
      s_trial = true; s_trial_t0 = 0;
      yupd_ver_str(running_version, v);
      snprintf(s_msg, sizeof s_msg, "new firmware %s on trial (boot %lu of %lu)", v, (unsigned long)nx.tries, (unsigned long)YUPD_MAX_TRIES);
      break;
    case YBOOT_ROLLBACK:
      // The state (failed = this version) is saved; swap back to the previous firmware.
      flip_swap_and_reset();
      snprintf(s_msg, sizeof s_msg, "rollback needed but the option bytes would not program");
      break;
    case YBOOT_NOT_SWAPPED:
      yupd_ver_str(cur.pending, v);
      snprintf(s_msg, sizeof s_msg, "update to %s did not take effect%s", v, nx.failed == cur.pending ? " (giving up on it)" : "");
      break;
    default:
      if (cur.failed) { yupd_ver_str(cur.failed, v); snprintf(s_msg, sizeof s_msg, "firmware %s was rolled back earlier", v); }
      break;
  }
}

void update_trial_tick(uint32_t now) {
  if (!s_trial) return;
  if (!s_trial_t0) { s_trial_t0 = now | 1u; return; }
  if (now - s_trial_t0 < TRIAL_CONFIRM_MS) return;
  yupd_state_t cur, nx;
  settings_upd_get(&cur);
  yupd_confirm(&cur, &nx);
  if (settings_upd_save(&nx)) {
    s_trial = false;
    char v[16]; yupd_ver_str(YUNA_FW_VERSION, v);
    snprintf(s_msg, sizeof s_msg, "firmware %s confirmed", v);
  }
}

// HardFault during a trial: reset so the boot counter does the rest (no hanging on a fault the user has to power off).
bool update_fault_reset(void) { return s_trial; }

// ── the install ──
static void ui(update_ui_t cb, const char* l1, const char* l2, int pct) { if (cb) cb(l1, l2, pct); }

int update_check_card(uint8_t* work, uint32_t work_len, update_ui_t cb, bool dry_run) {
  if (!face.upd_first) return UPD_NONE;
  if (work_len < 65536u) { snprintf(s_msg, sizeof s_msg, "YUNA.UPD: no work buffer"); return UPD_ERROR; }
  if (!face_upd_map()) { snprintf(s_msg, sizeof s_msg, "YUNA.UPD: cannot read the file"); return UPD_ERROR; }
  if (face.upd_size < YUPD_HDR_LEN || !face_upd_read(0, work, 1)) { snprintf(s_msg, sizeof s_msg, "YUNA.UPD: too short"); return UPD_ERROR; }

  yupd_hdr_t h;
  yupd_err_t e = yupd_parse(work, 512, YUNA_PUBKEY, &h);
  if (e == YUPD_OK && face.upd_size < YUPD_HDR_LEN + h.image_size) e = YUPD_E_SHORT;
  if (e != YUPD_OK) { snprintf(s_msg, sizeof s_msg, "YUNA.UPD refused: %s", yupd_err_str(e)); return UPD_REFUSED; }
  yupd_state_t cur; settings_upd_get(&cur);
  e = yupd_should_install(&h, YUNA_FW_VERSION, cur.failed);
  char v[16]; yupd_ver_str(h.fw_version, v);
  if (e != YUPD_OK) { snprintf(s_msg, sizeof s_msg, "YUNA.UPD %s skipped: %s", v, yupd_err_str(e)); return UPD_SKIPPED; }
  if (dry_run) { snprintf(s_msg, sizeof s_msg, "YUNA.UPD %s would install", v); return UPD_SKIPPED; }

  char title[32]; snprintf(title, sizeof title, "Updating to %s", v);
  const uint32_t size = h.image_size, nsect = (size + 511u) / 512u, chunk_sect = 128u;    // 64 KB at a time
  const uint32_t nflash = (size + SECTOR_BYTES - 1u) / SECTOR_BYTES;

  // 1. check the image on the card against the signed hash before touching flash
  ui(cb, title, "checking the file", 0);
  crypto_sha512_ctx hc; crypto_sha512_init(&hc);
  uint8_t first8[8] = {0};
  for (uint32_t s = 0; s < nsect; s += chunk_sect) {
    const uint32_t n = nsect - s < chunk_sect ? nsect - s : chunk_sect;
    if (!face_upd_read(1 + s, work, n)) { snprintf(s_msg, sizeof s_msg, "YUNA.UPD: card read error"); return UPD_ERROR; }
    if (s == 0) memcpy(first8, work, 8);
    const uint32_t bytes = (s + n) * 512u > size ? size - s * 512u : n * 512u;
    crypto_sha512_update(&hc, work, bytes);
    ui(cb, title, "checking the file", (int)(s * 20u / nsect));
  }
  uint8_t hash[64]; crypto_sha512_final(&hc, hash);
  e = yupd_check_image(&h, hash, first8);
  if (e != YUPD_OK) { snprintf(s_msg, sizeof s_msg, "YUNA.UPD refused: %s", yupd_err_str(e)); return UPD_REFUSED; }

  // 2. erase and write the other bank (the running code is never touched)
  const GPIO_PinState was_unmuted = HAL_GPIO_ReadPin(DAC_XSMT_PORT, DAC_XSMT_PIN);
  HAL_GPIO_WritePin(DAC_XSMT_PORT, DAC_XSMT_PIN, GPIO_PIN_RESET);       // mute: no noise while the flash is busy
  ui(cb, title, "erasing", 20);
  HAL_FLASH_Unlock();
  FLASH_EraseInitTypeDef er; memset(&er, 0, sizeof er);
  er.TypeErase = FLASH_TYPEERASE_SECTORS; er.Banks = FLASH_BANK_2; er.Sector = 0; er.NbSectors = nflash;
  er.VoltageRange = FLASH_VOLTAGE_RANGE_3;
  uint32_t bad = 0;
  bool ok = HAL_FLASHEx_Erase(&er, &bad) == HAL_OK;
  for (uint32_t s = 0; ok && s < nsect; s += chunk_sect) {
    const uint32_t n = nsect - s < chunk_sect ? nsect - s : chunk_sect;
    if (!face_upd_read(1 + s, work, n)) { ok = false; break; }
    const uint32_t off = s * 512u;
    const uint32_t bytes = off + n * 512u > size ? size - off : n * 512u;
    const uint32_t padded = (bytes + 31u) & ~31u;
    if (padded > bytes) memset(work + bytes, 0xFF, padded - bytes);
    for (uint32_t w = 0; ok && w < padded; w += 32u)
      ok = HAL_FLASH_Program(FLASH_TYPEPROGRAM_FLASHWORD, NEW_BANK_ADDR + off + w, (uint32_t)(work + w)) == HAL_OK;
    ui(cb, title, "writing", 20 + (int)(s * 60u / nsect));
  }
  HAL_FLASH_Lock();
  if (!ok) { HAL_GPIO_WritePin(DAC_XSMT_PORT, DAC_XSMT_PIN, was_unmuted); snprintf(s_msg, sizeof s_msg, "update failed while writing flash (nothing changed)"); return UPD_ERROR; }

  // 3. read back what is now in flash and check it against the signed hash
  ui(cb, title, "verifying", 80);
  SCB_InvalidateDCache_by_Addr((uint32_t*)NEW_BANK_ADDR, (int32_t)(nflash * SECTOR_BYTES));
  crypto_sha512_init(&hc);
  crypto_sha512_update(&hc, (const uint8_t*)NEW_BANK_ADDR, size);
  crypto_sha512_final(&hc, hash);
  e = yupd_check_image(&h, hash, (const uint8_t*)NEW_BANK_ADDR);
  if (e != YUPD_OK) { HAL_GPIO_WritePin(DAC_XSMT_PORT, DAC_XSMT_PIN, was_unmuted); snprintf(s_msg, sizeof s_msg, "update failed verification (nothing changed)"); return UPD_ERROR; }

  // 4. arm the trial and swap
  ui(cb, title, "restarting", 95);
  yupd_state_t nx; yupd_arm(&cur, h.fw_version, &nx);
  if (!settings_upd_save(&nx)) { HAL_GPIO_WritePin(DAC_XSMT_PORT, DAC_XSMT_PIN, was_unmuted); snprintf(s_msg, sizeof s_msg, "update failed: could not save its state (nothing changed)"); return UPD_ERROR; }
  flip_swap_and_reset();
  settings_upd_save(&cur);                                               // swap refused: disarm
  HAL_GPIO_WritePin(DAC_XSMT_PORT, DAC_XSMT_PIN, was_unmuted);
  snprintf(s_msg, sizeof s_msg, "update failed: option bytes refused (nothing changed)");
  return UPD_ERROR;
}

bool update_swap_state(void) { return swap_is_on(); }
