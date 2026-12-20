// Yuna — settings that survive power-off: a log of 32-byte records (one flash word each) in the last 128 KB sector
// of a flash bank. The last valid record wins; the sector is only erased when all 4,096 slots are used.
// Records hold the screen mode and, the firmware-update state (yupd.h) in their spare words.
//
// where the log lives. Firmware is linked into sectors 0-6 of the bank mapped at 0x08000000 (896 KB max,
// see stm32h743zi.ld); sector 7 of each bank is never part of an image. A firmware update writes the new image into
// sectors 0-6 of the other bank and then swaps the banks (SWAP_BANK option byte), so after an update the sector that
// holds the log is mapped at 0x080E0000 instead of 0x081E0000. Both places are scanned; the newest valid record
// decides where the log is, and new records go there. A board that has never been updated keeps using 0x081E0000.
// With SWAP_BANK the FLASH_*1 registers follow whatever bank is mapped at 0x08000000 (RM0433, HAL_FLASHEx_Erase
// note), so "bank 1" / "bank 2" below always mean the logical mapping.
//
// A write to the bank we are running from stalls the CPU for the length of the operation (a record: microseconds;
// erasing the full log, ~1 s every 4,096 saves). That only happens after an update, and the audio is DMA-driven.
//
// A power cut in the middle of writing a record can leave a flash word with a broken ECC; reading it would fault.
// HardFault_Handler (main.c) calls settings_fault_recover(): if the fault was a double-ECC error inside a sector 7,
// that sector is erased (registers only, no HAL, no SysTick) and the chip resets with default settings.
#include "board.h"
#include "ytext.h"
#include "yupd.h"
#include <string.h>

#define SET_BYTES  0x20000u
#define SET_NREC   (SET_BYTES / 32u)
#define SET_SECTOR 7u
static const uint32_t kSetAddr[2] = {0x080E0000u, 0x081E0000u};   // sector 7 of logical bank 1, bank 2
static const uint32_t kSetBank[2] = {FLASH_BANK_1, FLASH_BANK_2};

static int s_where = 1;                // which of the two holds the live log
static yt_setrec_t s_cur;              // the live values (a copy of the last record, or defaults)
static int s_free = 0;

uint8_t settings_screen(void) { return s_cur.screen; }
void settings_upd_get(yupd_state_t* u) { u->pending = s_cur.r[0]; u->tries = s_cur.r[1]; u->failed = s_cur.r[2]; u->attempts = s_cur.r[3]; }
int settings_where(void) { return s_where; }

void settings_load(void) {
  int best = -1, best_where = 1, frees[2] = {0, 0};
  uint32_t best_seq = 0;
  for (int w = 0; w < 2; w++) {
    SCB_InvalidateDCache_by_Addr((uint32_t*)kSetAddr[w], SET_BYTES);
    const yt_setrec_t* recs = (const yt_setrec_t*)kSetAddr[w];
    const int last = yt_settings_scan(recs, SET_NREC, &frees[w]);
    if (last >= 0 && (best < 0 || recs[last].seq > best_seq)) { best = last; best_where = w; best_seq = recs[last].seq; }
  }
  s_where = best_where; s_free = frees[best_where];
  memset(&s_cur, 0, sizeof s_cur);
  if (best >= 0) s_cur = ((const yt_setrec_t*)kSetAddr[best_where])[best];
  if (s_cur.screen > 4) s_cur.screen = 0;
}

static bool erase_sector(void) {
  FLASH_EraseInitTypeDef e = {0};
  e.TypeErase = FLASH_TYPEERASE_SECTORS; e.Banks = kSetBank[s_where]; e.Sector = SET_SECTOR; e.NbSectors = 1;
  e.VoltageRange = FLASH_VOLTAGE_RANGE_3;
  uint32_t bad = 0;
  return HAL_FLASHEx_Erase(&e, &bad) == HAL_OK;
}

static bool save(const yt_setrec_t* v) {
  static yt_setrec_t r __attribute__((aligned(32)));
  r = *v;
  r.magic = YT_SET_MAGIC; r.seq = s_cur.seq + 1;
  r.sum = yt_setrec_sum(&r);
  HAL_FLASH_Unlock();
  bool ok = true;
  if (s_free >= (int)SET_NREC) { ok = erase_sector(); s_free = 0; }    // full: start the log again
  if (ok) ok = HAL_FLASH_Program(FLASH_TYPEPROGRAM_FLASHWORD, kSetAddr[s_where] + (uint32_t)s_free * 32u, (uint32_t)&r) == HAL_OK;
  HAL_FLASH_Lock();
  SCB_InvalidateDCache_by_Addr((uint32_t*)kSetAddr[s_where], SET_BYTES);
  if (ok) { s_free++; s_cur = r; }
  return ok;
}

// USB drive mode switched off with the serial 'u' key (bench work), kept across power cycles. r0 = 1: off.
bool settings_drive_off(void) { return s_cur.r0 == 1; }
bool settings_save_drive_off(bool off) {
  if ((s_cur.r0 == 1) == off && s_cur.seq) return true;
  yt_setrec_t v = s_cur; v.r0 = off ? 1 : 0;
  return save(&v);
}

bool settings_save_screen(uint8_t m) {
  if (m == s_cur.screen && s_cur.seq) return true;
  yt_setrec_t v = s_cur; v.screen = m;
  return save(&v);
}

bool settings_upd_save(const yupd_state_t* u) {
  yupd_state_t c; settings_upd_get(&c);
  if (!memcmp(&c, u, sizeof c) && s_cur.seq) return true;
  yt_setrec_t v = s_cur;
  v.r[0] = u->pending; v.r[1] = u->tries; v.r[2] = u->failed; v.r[3] = u->attempts;
  return save(&v);
}

// Called from the HardFault handler. Registers only. Returns false if the fault was not ours.
static bool recover_bank(volatile uint32_t* sr, volatile uint32_t* ccr, volatile uint32_t* cr, volatile uint32_t* keyr,
                         volatile uint32_t* fa) {
  if (!(*sr & FLASH_SR_DBECCERR)) return false;
  const uint32_t word = *fa & FLASH_ECC_FA_FAIL_ECC_ADDR;       // 32-byte flash word index inside the bank
  if (word < (SET_SECTOR * 0x20000u) / 32u) return false;       // not in sector 7: not a settings record, leave it
  *ccr = FLASH_CCR_CLR_DBECCERR | FLASH_CCR_CLR_SNECCERR;
  if (*cr & FLASH_CR_LOCK) { *keyr = 0x45670123u; *keyr = 0xCDEF89ABu; }
  while (*sr & (FLASH_SR_QW | FLASH_SR_BSY)) {}
  *cr = (*cr & ~(FLASH_CR_SNB | FLASH_CR_PSIZE)) | FLASH_CR_SER | (SET_SECTOR << FLASH_CR_SNB_Pos) | FLASH_CR_PSIZE_1;
  *cr |= FLASH_CR_START;
  while (*sr & (FLASH_SR_QW | FLASH_SR_BSY)) {}
  *cr &= ~FLASH_CR_SER;
  *cr |= FLASH_CR_LOCK;
  return true;
}
bool settings_fault_recover(void) {
  const bool a = recover_bank(&FLASH->SR1, &FLASH->CCR1, &FLASH->CR1, &FLASH->KEYR1, &FLASH->ECC_FA1);
  const bool b = recover_bank(&FLASH->SR2, &FLASH->CCR2, &FLASH->CR2, &FLASH->KEYR2, &FLASH->ECC_FA2);
  return a || b;
}
