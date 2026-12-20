// Yuna: firmware update file checks and the trial/rollback decision (see yupd.h). No HAL.
#include "yupd.h"
#include "monocypher-ed25519.h"
#include <string.h>
#include <stdio.h>

static uint16_t rd16(const uint8_t* p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static uint32_t rd32(const uint8_t* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24); }

const char* yupd_err_str(yupd_err_t e) {
  switch (e) {
    case YUPD_OK:              return "ok";
    case YUPD_E_SHORT:         return "file too short";
    case YUPD_E_MAGIC:         return "not a Yuna update file";
    case YUPD_E_HDRVER:        return "made for a newer installer";
    case YUPD_E_PRODUCT:       return "firmware for a different module";
    case YUPD_E_HW:            return "firmware for a different board";
    case YUPD_E_SIZE:          return "image size out of range";
    case YUPD_E_ADDR:          return "wrong load address";
    case YUPD_E_KEY:           return "signed with an unknown key";
    case YUPD_E_SIG:           return "signature check failed";
    case YUPD_E_HASH:          return "image does not match its signature";
    case YUPD_E_VECTORS:       return "image is not valid firmware";
    case YUPD_E_OLD:           return "not newer than the running firmware";
    case YUPD_E_FAILED_BEFORE: return "this version failed before (rolled back)";
  }
  return "?";
}

yupd_err_t yupd_parse(const uint8_t* b, uint32_t len, const uint8_t pubkey[32], yupd_hdr_t* h) {
  memset(h, 0, sizeof *h);
  if (!b || len < YUPD_HDR_LEN) return YUPD_E_SHORT;
  if (rd32(b) != YUPD_MAGIC) return YUPD_E_MAGIC;
  h->hdr_ver = rd16(b + 4); h->hdr_len = rd16(b + 6);
  if (h->hdr_ver != 1 || h->hdr_len != YUPD_HDR_LEN) return YUPD_E_HDRVER;
  memcpy(h->product, b + 8, 8); h->product[8] = 0;
  // exactly "YUNA" then zero padding: no prefix tricks ("YUNAX" must not pass)
  if (memcmp(b + 8, "YUNA\0\0\0\0", 8) != 0) return YUPD_E_PRODUCT;
  h->hw_family = rd16(b + 16);
  if (h->hw_family != YUPD_HW_FAMILY) return YUPD_E_HW;
  h->fw_version = rd32(b + 20); h->image_size = rd32(b + 24); h->load_addr = rd32(b + 28);
  h->key_id = rd32(b + 32); h->flags = rd32(b + 36);
  memcpy(h->image_sha512, b + 40, 64);
  memcpy(h->sig, b + 448, 64);
  if (h->image_size < 1024u || h->image_size > YUPD_MAX_IMAGE) return YUPD_E_SIZE;
  if (h->load_addr != YUPD_LOAD_ADDR) return YUPD_E_ADDR;
  if (h->key_id != rd32(pubkey)) return YUPD_E_KEY;
  if (crypto_ed25519_check(h->sig, pubkey, b, YUPD_SIGNED_LEN) != 0) return YUPD_E_SIG;
  return YUPD_OK;
}

yupd_err_t yupd_check_image(const yupd_hdr_t* h, const uint8_t computed[64], const uint8_t first8[8]) {
  // constant-time compare is not needed (the hash is public), but cheap
  uint8_t d = 0; for (int i = 0; i < 64; i++) d |= (uint8_t)(computed[i] ^ h->image_sha512[i]);
  if (d) return YUPD_E_HASH;
  const uint32_t sp = rd32(first8), pc = rd32(first8 + 4);
  const bool sp_ok = (sp > 0x20000000u && sp <= 0x20020000u) ||      // DTCM (this firmware's stack)
                     (sp > 0x24000000u && sp <= 0x24080000u);         // AXI SRAM
  const bool pc_ok = (pc & 1u) && pc >= h->load_addr + 8u && pc < h->load_addr + h->image_size;
  if (!sp_ok || !pc_ok) return YUPD_E_VECTORS;
  return YUPD_OK;
}

yupd_err_t yupd_should_install(const yupd_hdr_t* h, uint32_t running, uint32_t failed_ver) {
  if (h->fw_version <= running) return YUPD_E_OLD;
  if (failed_ver && h->fw_version == failed_ver) return YUPD_E_FAILED_BEFORE;
  return YUPD_OK;
}

void yupd_ver_str(uint32_t v, char* buf) {
  snprintf(buf, 16, "%lu.%lu.%lu", (unsigned long)(v / 1000u), (unsigned long)(v / 100u % 10u), (unsigned long)(v % 100u));
}

// attempts word = (version << 8) | count
static uint32_t att_ver(uint32_t a) { return a >> 8; }
static uint32_t att_cnt(uint32_t a) { return a & 0xFFu; }

yupd_boot_t yupd_boot_decide(const yupd_state_t* cur, uint32_t running, yupd_state_t* next) {
  *next = *cur;
  if (cur->pending == 0) return YBOOT_NORMAL;
  if (cur->pending == running) {
    const uint32_t t = cur->tries + 1u;
    if (t > YUPD_MAX_TRIES) {
      next->failed = cur->pending; next->pending = 0; next->tries = 0; next->attempts = 0;
      return YBOOT_ROLLBACK;
    }
    next->tries = t;
    return YBOOT_TRIAL;
  }
  // Pending, but we are not that version: the bank swap never took effect (power cut between writing the new image
  // and the option-byte launch, or the option byte was refused). Forget it; after YUPD_MAX_ATTEMPTS tries of the same
  // version, stop retrying it until a newer version comes along.
  next->pending = 0; next->tries = 0;
  if (att_ver(cur->attempts) == cur->pending && att_cnt(cur->attempts) >= YUPD_MAX_ATTEMPTS) next->failed = cur->pending;
  return YBOOT_NOT_SWAPPED;
}

void yupd_confirm(const yupd_state_t* cur, yupd_state_t* next) {
  *next = *cur;
  next->pending = 0; next->tries = 0; next->attempts = 0;
}

void yupd_arm(const yupd_state_t* cur, uint32_t v, yupd_state_t* next) {
  *next = *cur;
  next->pending = v; next->tries = 0;
  const uint32_t c = att_ver(cur->attempts) == v ? att_cnt(cur->attempts) + 1u : 1u;
  next->attempts = (v << 8) | (c > 255u ? 255u : c);
}
