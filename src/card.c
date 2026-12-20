// The microSD card: mounting it (clips, lines, subtitles, packs), hot-plug, firmware updates from YUNA.UPD, and USB
// drive mode (the card lent to a computer as a disk, and taken back when it is ejected).
#include "app.h"

// ── microSD hot-plug (card detect on PD3). Polarity is learned: the level seen when a card mounts = "card in".
//    Any change while the face is running = card out: stop at once. Any change while it is not = try to mount. ──
static int cd_in_level = -1;
static uint8_t cd_last = 0; static bool cd_init = false;
static uint32_t cd_cand_t = 0, cd_mount_at = 0;
static void bus_inventory(void) {   // tell the band which packs are on this card
  ybus_t* b = bus_get(); if (!b) return;
  ybus_pack_t inv[MAX_PACKS]; int n = 0;
  for (int p = 0; p < n_packs_ok && n < YBUS_MAX_INV; p++, n++) {
    memset(&inv[n], 0, sizeof inv[n]);
    memcpy(inv[n].id, packs[p].m.id, sizeof inv[n].id);
    inv[n].version = packs[p].m.version;
    inv[n].size_mb = (face.clip[packs[p].clip].frames * 232u + 2047u) / 2048u;    // 232 sectors a record, 2048 a MB
    inv[n].flags = (uint8_t)packs[p].m.flags;
  }
  ybus_set_inventory(b, inv, n);
}
void card_mount(void) {
  face_open();
  load_lines();
  note_on = false;
  if (lines_bad) {   // name the first bad LINE file
    const int k = (lines_bad & 1) ? 0 : (lines_bad & 2) ? 1 : 2;
    snprintf(card_note, sizeof card_note, "Card: LINE%d.BIN bad - re-copy", k + 1);
    note_on = true; note_t0 = HAL_GetTick();
  }
  load_subs();
  load_packs();
  bus_inventory();
  card_checked = true;
  if (face.ok) cd_in_level = st.sd_cd;
}

// ── firmware update screen + check (YUNA.UPD on the card; update.c). Runs with the face stopped. ──
static void upd_screen(const char* l1, const char* l2, int pct) {
  uint8_t* fb = vb[0];
  while (lcd_dma_busy()) {}
  yt_fill(fb, YT_BLACK);
  yt_aa(fb, (YT_W - yt_aa_w(l1, YT_AA12)) / 2, 60, YT_AA12, YT_WHITE, l1, 256);
  char rows[4][YT_MAXCOLS + 1];
  const int nr = yt_wrap(l2, 19, rows, 4);
  for (int r = 0; r < nr && r < 4; r++) yt_aa(fb, (YT_W - yt_aa_w(rows[r], YT_AA12)) / 2, 92 + r * 24, YT_AA12, YT_GREY, rows[r], 256);
  if (pct >= 0) {
    yt_rect(fb, 30, 150, 180, 12, YT_GREY);
    yt_rect(fb, 32, 152, 176 * (pct > 100 ? 100 : pct) / 100, 8, YT_WHITE);
    yt_aa(fb, (YT_W - yt_aa_w("don't switch off", YT_AA12)) / 2, 180, YT_AA12, YT_YELLOW, "don't switch off", 256);
  }
  SCB_CleanDCache_by_Addr((uint32_t*)fb, 115200);
  HAL_GPIO_WritePin(LCD_BL_PORT, LCD_BL_PIN, GPIO_PIN_SET);
  lcd_frame_dma(fb);
  usb_poll();                                   // keep the serial port and the knobs alive between steps
}
static int upd_last = UPD_NONE;
void update_check(bool dry_run) {
  if (!face.upd_first) { upd_last = UPD_NONE; return; }
  if (video_on) video_stop();
  while (lcd_dma_busy()) {}
  upd_last = update_check_card(fbuf_axi[1], sizeof fbuf_axi[1], upd_screen, dry_run);   // returns only if not installed
  if (upd_last != UPD_NONE && update_message()[0]) {
    out("%s\r\n", update_message());
    if (!dry_run && upd_last != UPD_SKIPPED) {  // refused or failed: say so on screen for a moment (a skip is silent)
      upd_screen("Update not installed", update_message() + (strncmp(update_message(), "YUNA.UPD ", 9) ? 0 : 9), -1);
      const uint32_t t0 = HAL_GetTick(); while (HAL_GetTick() - t0 < 3000) { usb_poll(); panel_logic(); }
    }
  }
}
void card_step(uint32_t now) {
  if (msc_owner() != MSC_YUNA) { cd_cand_t = 0; cd_init = false; return; }   // lent to a computer
  const uint8_t l = st.sd_cd;
  if (!cd_init) { cd_last = l; cd_init = true; return; }
  if (l != cd_last) {
    if (!cd_cand_t) cd_cand_t = now | 1u;
    else if (now - cd_cand_t >= 80) {                           // steady for 80 ms: a real edge
      cd_last = l; cd_cand_t = 0;
      if (face.ok && (cd_in_level < 0 || l != cd_in_level)) {  // card out
        if (video_on) video_stop();
        face.ok = false; face.fail = "card removed"; n_lines = 0; n_slots = 0; lines_bad = 0; n_subs = 0; n_pk_lines = 0; n_packs_ok = 0; cur_line = -1; sub_line = -1;
        bus_inventory();
        screen_apply();
      } else if (!face.ok) cd_mount_at = now + 400;            // card in: let it settle, then mount
    }
  } else cd_cand_t = 0;
  if (cd_mount_at && (int32_t)(now - cd_mount_at) >= 0) { cd_mount_at = 0; card_mount(); update_check(false); screen_apply(); }
}

// ── USB drive mode (msc.c): the computer asked for the card -> stop the face, lend it; ejected -> take it back ──
static uint32_t usb_scr_t = 0;
static void usb_screen(void) {
  uint8_t* fb = vb[0];
  while (lcd_dma_busy()) {}
  uint32_t rd, wr, er; msc_counts(&rd, &wr, &er);
  yt_fill(fb, YT_BLACK);
  yt_aa(fb, (YT_W - yt_aa_w("USB DRIVE", YT_AA16)) / 2, 30, YT_AA16, YT_WHITE, "USB DRIVE", 256);
  const char* l[4] = {"Yuna's card is on", "your computer.", "Eject the drive to", "give her card back."};
  for (int i = 0; i < 4; i++) yt_aa(fb, (YT_W - yt_aa_w(l[i], YT_AA12)) / 2, 76 + i * 24, YT_AA12, YT_GREY, l[i], 256);
  char b[40]; snprintf(b, sizeof b, "in %lu MB  out %lu MB", (unsigned long)(rd / 2048u), (unsigned long)(wr / 2048u));
  yt_aa(fb, (YT_W - yt_aa_w(b, YT_AA12)) / 2, 180, YT_AA12, YT_GREY, b, 256);
  if (er) { snprintf(b, sizeof b, "%lu card errors", (unsigned long)er); yt_aa(fb, (YT_W - yt_aa_w(b, YT_AA12)) / 2, 206, YT_AA12, YT_YELLOW, b, 256); }
  SCB_CleanDCache_by_Addr((uint32_t*)fb, 115200);
  HAL_GPIO_WritePin(LCD_BL_PORT, LCD_BL_PIN, GPIO_PIN_SET);
  lcd_frame_dma(fb);
}
bool usb_step(uint32_t now) {          // true while the computer has the card (the caller skips the face)
  const msc_owner_t o = msc_owner();
  if (o == MSC_WANTED) {
    if (video_on) video_stop();
    while (lcd_dma_busy()) {}
    cd_mount_at = 0;
    face.ok = false; face.fail = "on the computer (USB drive)";
    n_lines = 0; n_slots = 0; lines_bad = 0; n_subs = 0; n_pk_lines = 0; n_packs_ok = 0; cur_line = -1; sub_line = -1;
    bus_inventory();
    msc_grant();
    out("USB drive: the card is on the computer now (eject it to give it back)\r\n");
    usb_scr_t = 0;
  }
  if (msc_owner() == MSC_HOST) {
    if (scr_mode != SCR_OFF && (!usb_scr_t || now - usb_scr_t >= 1000) && !lcd_dma_busy()) { usb_screen(); usb_scr_t = now; }
    return true;
  }
  if (msc_take_released()) {
    out("USB drive: card back (%s)\r\n", msc_dirty() ? "changed" : "unchanged");
    card_mount();
    update_check(false);
    screen_apply();
  }
  return false;
}
