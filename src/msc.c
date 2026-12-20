// Yuna: USB drive mode: with USB-C plugged into a computer, Yuna's microSD card shows up as a disk.
//
// The card has one owner at a time:
//   YUNA    Yuna plays from it. The computer sees "not ready" — but asking is a request: the main loop stops the
//           face, shows the USB screen and hands the card over (WANTED -> HOST), usually within a second.
//   HOST    the computer reads and writes it. Yuna keeps singing (the voice never needs the card).
//   Eject in Finder, or unplugging the cable (USB suspend / reset), ends it: RELEASED -> the main loop re-reads the
//           card, installs YUNA.UPD if there is a newer one, and the face comes back.
//   After an eject the disk stays away (reported as "no medium") until the cable is plugged in again, so the computer
//   does not grab it straight back.
// Serial key 'u' switches drive mode off (bench work with the serial port only).
//
// Every callback runs from tud_task(), i.e. in the main context (also from inside lcd_flush via usb_poll). Yuna only
// touches the card from the main loop while she owns it, so the two never use the SDMMC at the same time.
#include "tusb.h"
#include "board.h"
#include "face.h"
#include "msc.h"
#include <string.h>

static volatile msc_owner_t s_own = MSC_YUNA;
static bool s_enabled = true;
static bool s_ejected = false;             // ejected since the last enumeration: stay away until replugged
static bool s_dirty = false;               // the computer wrote something
static uint32_t s_rd_blocks = 0, s_wr_blocks = 0, s_errors = 0;

msc_owner_t msc_owner(void) { return s_own; }
void msc_set_enabled(bool on) { s_enabled = on; if (!on && s_own == MSC_WANTED) s_own = MSC_YUNA; }
bool msc_enabled(void) { return s_enabled; }
bool msc_dirty(void) { return s_dirty; }
void msc_counts(uint32_t* rd, uint32_t* wr, uint32_t* err) { *rd = s_rd_blocks; *wr = s_wr_blocks; *err = s_errors; }

void msc_grant(void) {                      // main loop: the face is stopped, the card is the computer's now
  if (s_own != MSC_WANTED) return;
  face_card_init();
  s_dirty = false;
  s_own = MSC_HOST;
}
bool msc_take_released(void) {             // main loop: true once when the computer let go
  if (s_own != MSC_RELEASED) return false;
  s_own = MSC_YUNA;
  return true;
}
static void host_gone(void) {
  if (s_own == MSC_HOST) s_own = MSC_RELEASED;
  else if (s_own == MSC_WANTED) s_own = MSC_YUNA;
}

// ── TinyUSB device events ──
void tud_mount_cb(void) { s_ejected = false; }
void tud_umount_cb(void) { host_gone(); }
void tud_suspend_cb(bool remote_wakeup_en) { (void)remote_wakeup_en; host_gone(); }   // cable out (no VBUS sense) or computer asleep

// ── SCSI ──
void tud_msc_inquiry_cb(uint8_t lun, uint8_t vendor_id[8], uint8_t product_id[16], uint8_t product_rev[4]) {
  (void)lun;
  memcpy(vendor_id, "LMM     ", 8);
  memcpy(product_id, "Yuna card       ", 16);
  memcpy(product_rev, "0.9 ", 4);
}

bool tud_msc_test_unit_ready_cb(uint8_t lun) {
  (void)lun;
  if (s_own == MSC_HOST) return true;
  if (!s_enabled || s_ejected || !face_card_blocks()) {
    tud_msc_set_sense(lun, SCSI_SENSE_NOT_READY, 0x3A, 0x00);             // medium not present
    return false;
  }
  if (s_own == MSC_YUNA) s_own = MSC_WANTED;                              // ask the main loop for the card
  tud_msc_set_sense(lun, SCSI_SENSE_NOT_READY, 0x04, 0x01);               // becoming ready
  return false;
}

void tud_msc_capacity_cb(uint8_t lun, uint32_t* block_count, uint16_t* block_size) {
  (void)lun;
  *block_count = s_own == MSC_HOST ? face_card_blocks() : 0;
  *block_size = 512;
}

bool tud_msc_start_stop_cb(uint8_t lun, uint8_t power_condition, bool start, bool load_eject) {
  (void)lun; (void)power_condition;
  if (load_eject && !start) { s_ejected = true; host_gone(); }           // Finder "Eject"
  return true;
}

bool tud_msc_prevent_allow_medium_removal_cb(uint8_t lun, uint8_t prohibit_removal, uint8_t control) {
  (void)lun; (void)prohibit_removal; (void)control;
  return true;
}

bool tud_msc_is_writable_cb(uint8_t lun) { (void)lun; return true; }

int32_t tud_msc_read10_cb(uint8_t lun, uint32_t lba, uint32_t offset, void* buffer, uint32_t bufsize) {
  if (s_own != MSC_HOST) { tud_msc_set_sense(lun, SCSI_SENSE_NOT_READY, 0x04, 0x01); return -1; }
  if ((offset | bufsize) & 511u) { tud_msc_set_sense(lun, SCSI_SENSE_ILLEGAL_REQUEST, 0x24, 0x00); return -1; }
  const uint32_t n = bufsize / 512u;
  if (!face_card_read(lba + offset / 512u, (uint8_t*)buffer, n)) {
    s_errors++; tud_msc_set_sense(lun, SCSI_SENSE_MEDIUM_ERROR, 0x11, 0x00); return -1;   // unrecovered read error
  }
  s_rd_blocks += n;
  return (int32_t)bufsize;
}

int32_t tud_msc_write10_cb(uint8_t lun, uint32_t lba, uint32_t offset, uint8_t* buffer, uint32_t bufsize) {
  if (s_own != MSC_HOST) { tud_msc_set_sense(lun, SCSI_SENSE_NOT_READY, 0x04, 0x01); return -1; }
  if ((offset | bufsize) & 511u) { tud_msc_set_sense(lun, SCSI_SENSE_ILLEGAL_REQUEST, 0x24, 0x00); return -1; }
  const uint32_t n = bufsize / 512u;
  if (!face_card_write(lba + offset / 512u, buffer, n)) {
    s_errors++; tud_msc_set_sense(lun, SCSI_SENSE_MEDIUM_ERROR, 0x0C, 0x00); return -1;   // write error
  }
  s_wr_blocks += n; s_dirty = true;
  return (int32_t)bufsize;
}

int32_t tud_msc_scsi_cb(uint8_t lun, uint8_t const scsi_cmd[16], void* buffer, uint16_t bufsize) {
  (void)buffer; (void)bufsize;
  switch (scsi_cmd[0]) {
    case 0x35:                               // SYNCHRONIZE CACHE (10): writes are already on the card
      return 0;
    default:
      tud_msc_set_sense(lun, SCSI_SENSE_ILLEGAL_REQUEST, 0x20, 0x00);     // invalid command
      return -1;
  }
}
