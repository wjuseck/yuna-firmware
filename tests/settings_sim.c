// Host simulation of settings.c (the flash log) + the update trial state machine across resets and bank swaps.
// The flash is mmap'ed at its real address (0x08000000, 2 MB) so settings.c runs unmodified. Physical banks A/B;
// "swap" exchanges which one appears at 0x08000000 (what the SWAP_BANK option byte does).
#define _GNU_SOURCE
#include "board.h"
#include "ytext.h"
#include "yupd.h"
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>

void settings_load(void);
uint8_t settings_screen(void);
bool settings_save_screen(uint8_t m);
void settings_upd_get(yupd_state_t* u);
bool settings_upd_save(const yupd_state_t* u);
int settings_where(void);
bool settings_drive_off(void);
bool settings_save_drive_off(bool off);
bool settings_fault_recover(void);

FLASH_TypeDef g_flash_regs;
static uint8_t* const F = (uint8_t*)0x08000000;
static uint8_t phys[2][0x100000];        // physical banks
static int swapped = 0;                  // 0: phys[0] at 0x08000000
static bool unlocked = false;
static long fails = 0, checks = 0;
static long cut_after = -1;              // power cut: the Nth program writes only half its word
#define CHECK(c) do { checks++; if (!(c)) { fails++; printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); } } while (0)

static void map_out(void) { memcpy(F, phys[swapped], 0x100000); memcpy(F + 0x100000, phys[!swapped], 0x100000); }
static void map_in(void) { memcpy(phys[swapped], F, 0x100000); memcpy(phys[!swapped], F + 0x100000, 0x100000); }

HAL_StatusTypeDef HAL_FLASH_Unlock(void) { unlocked = true; return HAL_OK; }
HAL_StatusTypeDef HAL_FLASH_Lock(void) { unlocked = false; return HAL_OK; }
HAL_StatusTypeDef HAL_FLASHEx_Erase(FLASH_EraseInitTypeDef* e, uint32_t* bad) {
  if (!unlocked) return HAL_ERROR;
  const uint32_t base = e->Banks == FLASH_BANK_1 ? 0 : 0x100000;      // logical bank (follows the swap)
  for (uint32_t s = e->Sector; s < e->Sector + e->NbSectors; s++) memset(F + base + s * 0x20000, 0xFF, 0x20000);
  *bad = 0xFFFFFFFF; map_in(); return HAL_OK;
}
HAL_StatusTypeDef HAL_FLASH_Program(uint32_t type, uint32_t addr, uintptr_t data) {
  if (!unlocked || type != FLASH_TYPEPROGRAM_FLASHWORD || (addr & 31) || addr < 0x08000000 || addr >= 0x08200000) return HAL_ERROR;
  uint8_t* d = F + (addr - 0x08000000); const uint8_t* s = (const uint8_t*)(uintptr_t)data;
  for (int i = 0; i < 32; i++) if (d[i] != 0xFF) return HAL_ERROR;   // NOR: no programming twice
  int n = 32;
  if (cut_after == 0) n = 13;                                         // power cut mid-word
  if (cut_after >= 0) cut_after--;
  for (int i = 0; i < n; i++) d[i] &= s[i];
  map_in();
  return n == 32 ? HAL_OK : HAL_ERROR;
}
static void reset(void) { map_out(); settings_load(); }
static void do_swap(void) { map_in(); swapped = !swapped; reset(); }

// one boot of firmware `running`, as update_boot() does it
static yupd_boot_t boot(uint32_t running) {
  reset();
  yupd_state_t cur, nx; settings_upd_get(&cur);
  const yupd_boot_t r = yupd_boot_decide(&cur, running, &nx);
  if (memcmp(&cur, &nx, sizeof cur)) CHECK(settings_upd_save(&nx));
  return r;
}
static void install(uint32_t v) {        // as update_check_card() step 4: arm, then swap
  yupd_state_t cur, nx; settings_upd_get(&cur); yupd_arm(&cur, v, &nx); CHECK(settings_upd_save(&nx)); do_swap();
}
static void confirm(void) { yupd_state_t cur, nx; settings_upd_get(&cur); yupd_confirm(&cur, &nx); CHECK(settings_upd_save(&nx)); }

int main(void) {
  void* m = mmap(F, 0x200000, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
  if (m != F) { printf("cannot map the simulated flash at 0x08000000\n"); return 1; }
  memset(phys, 0xFF, sizeof phys);
  memset(phys[0], 0xA5, 7 * 0x20000);    // running firmware in sectors 0-6 of bank A

  // fresh board: defaults, log goes to logical bank 2 (0x081E0000)
  reset(); CHECK(settings_screen() == 0 && settings_where() == 1);
  CHECK(settings_save_screen(2)); reset(); CHECK(settings_screen() == 2);
  CHECK(boot(900) == YBOOT_NORMAL);

  // 1. good update 900 -> 910: written into bank B sectors 0-6 (never sector 7), armed, swapped, boots on trial, confirms
  memset(F + 0x100000, 0x5A, 7 * 0x20000); map_in();
  install(910);
  CHECK(settings_where() == 0);           // the log (physical bank B, sector 7) is now at 0x080E0000
  CHECK(settings_screen() == 2);          // screen mode survived the swap
  CHECK(boot(910) == YBOOT_TRIAL);
  CHECK(boot(910) == YBOOT_TRIAL);        // power cut before the confirm: second try
  confirm();
  CHECK(boot(910) == YBOOT_NORMAL);
  { yupd_state_t u; settings_upd_get(&u); CHECK(u.pending == 0 && u.failed == 0); }

  // 2. bad update 920: fails three boots, rolls back, the old firmware (910) remembers 920 failed
  install(920);
  for (int i = 0; i < 3; i++) CHECK(boot(920) == YBOOT_TRIAL);
  CHECK(boot(920) == YBOOT_ROLLBACK); do_swap();
  CHECK(boot(910) == YBOOT_NORMAL);
  { yupd_state_t u; settings_upd_get(&u); CHECK(u.failed == 920 && u.pending == 0); }
  { yupd_hdr_t h; memset(&h, 0, sizeof h); h.fw_version = 920; yupd_state_t u; settings_upd_get(&u);
    CHECK(yupd_should_install(&h, 910, u.failed) == YUPD_E_FAILED_BEFORE); h.fw_version = 921;
    CHECK(yupd_should_install(&h, 910, u.failed) == YUPD_OK); }
  CHECK(settings_screen() == 2);

  // 3. swap never happened (option bytes refused, or the board was reflashed by DFU): cleared; twice -> given up
  { yupd_state_t cur, nx; settings_upd_get(&cur); yupd_arm(&cur, 930, &nx); CHECK(settings_upd_save(&nx)); }
  CHECK(boot(910) == YBOOT_NOT_SWAPPED);
  { yupd_state_t cur, nx; settings_upd_get(&cur); yupd_arm(&cur, 930, &nx); CHECK(settings_upd_save(&nx)); }
  CHECK(boot(910) == YBOOT_NOT_SWAPPED);
  { yupd_state_t u; settings_upd_get(&u); CHECK(u.failed == 930); }

  // 4. the log fills up (4,096 records) and starts over; nothing is lost across the wrap, in either bank position
  for (int i = 0; i < 5000; i++) { CHECK(settings_save_screen((uint8_t)(i % 5))); if (i % 997 == 0) reset(); }
  reset(); CHECK(settings_screen() == 4999 % 5);
  { yupd_state_t u; settings_upd_get(&u); CHECK(u.failed == 930); }       // update state carried through the wrap

  // 5. power cut in the middle of writing a record: the half record is ignored, the previous values stand
  const uint8_t before = settings_screen();
  cut_after = 0; CHECK(!settings_save_screen((uint8_t)((before + 1) % 5))); cut_after = -1;
  reset(); CHECK(settings_screen() == before);
  CHECK(settings_save_screen((uint8_t)((before + 2) % 5))); reset(); CHECK(settings_screen() == (before + 2) % 5);

  // 5b. USB drive mode off (serial 'u') persists, survives a bank swap, and does not disturb the other values
  CHECK(!settings_drive_off()); CHECK(settings_save_drive_off(true)); reset(); CHECK(settings_drive_off());
  { const uint8_t sc = settings_screen(); do_swap(); CHECK(settings_drive_off() && settings_screen() == sc); do_swap(); }
  CHECK(settings_save_drive_off(false)); reset(); CHECK(!settings_drive_off());

  // 6. the installer must never touch the log: erasing sectors 0-6 of the other bank keeps every setting
  { FLASH_EraseInitTypeDef e = {FLASH_TYPEERASE_SECTORS, FLASH_BANK_2, 0, 7, 0}; uint32_t bad; HAL_FLASH_Unlock(); HAL_FLASHEx_Erase(&e, &bad); HAL_FLASH_Lock(); }
  reset(); CHECK(settings_screen() == (before + 2) % 5);

  // 7. both banks hold a log (a board reflashed by DFU after an update): the newest record wins
  { // write an older-looking valid record into the other bank's sector 7
    const int w = settings_where(); const uint32_t other = w ? 0x080E0000u : 0x081E0000u;
    uint8_t* p = F + (other - 0x08000000); memset(p, 0xFF, 0x20000);
    yt_setrec_t r; memset(&r, 0, sizeof r); r.magic = YT_SET_MAGIC; r.seq = 1; r.screen = 3; r.sum = yt_setrec_sum(&r);
    memcpy(p, &r, 32); map_in();
    reset(); CHECK(settings_where() == w && settings_screen() == (before + 2) % 5);
  }

  // 8. ECC fault recovery only erases sector 7 (and only when the fault address is inside it)
  g_flash_regs.SR1 = FLASH_SR_DBECCERR; g_flash_regs.ECC_FA1 = 0x6FFF; CHECK(!settings_fault_recover());
  g_flash_regs.SR1 = FLASH_SR_DBECCERR; g_flash_regs.ECC_FA1 = 0x7000; CHECK(settings_fault_recover());
  CHECK((g_flash_regs.CR1 & FLASH_CR_SNB) == (7u << FLASH_CR_SNB_Pos));
  g_flash_regs.SR1 = 0; g_flash_regs.SR2 = 0; CHECK(!settings_fault_recover());

  printf("settings_sim: %ld checks, %ld failed\n", checks, fails);
  return fails ? 1 : 0;
}
