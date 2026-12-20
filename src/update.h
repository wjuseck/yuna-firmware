// Yuna: firmware update from the card (update.c).
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "yupd.h"

enum { UPD_NONE = 0, UPD_SKIPPED = 1, UPD_REFUSED = 2, UPD_ERROR = 3 };   // update_check_card() never returns on success
typedef void (*update_ui_t)(const char* line1, const char* line2, int pct);

void update_boot(uint32_t running_version);       // first thing after settings_load(): trial / rollback bookkeeping
void update_trial_tick(uint32_t now);             // main loop: confirms the new firmware after 20 s of normal running
bool update_on_trial(void);
bool update_fault_reset(void);                    // HardFault: reset instead of hanging while on trial
yupd_boot_t update_boot_result(void);
const char* update_message(void);                 // last thing the updater has to say ("" = nothing)
bool update_swap_state(void);                     // SWAP_BANK currently on (diagnostics)
// After the card is mounted: if YUNA.UPD is there and should install, install it (resets on success).
// work = a 32-byte aligned RAM buffer of >= 64 KB nobody else is using. dry_run: check only.
int  update_check_card(uint8_t* work, uint32_t work_len, update_ui_t cb, bool dry_run);
