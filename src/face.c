// Face clips from the microSD card (docs/CARD.md lists every file, what it is for and its format).
//
// Card: FAT32, clips in the root directory. A frame is 240x240 RGB565 in wire byte order (high byte first),
// 115,200 bytes. Clips without sound are frames back to back; clips with sound (REEL.BIN, LINE1-3.BIN, *.YPK) are
// records of a frame + 1,600 s16 samples of 48 kHz mono sound, padded to 232 sectors, played at 30 fps with the
// sound as the clock. Frame rate and sound are set by the file name (dir_done below), not stored in the file.
// No FatFS: a small FAT32 reader finds the files, walks each cluster chain once into an extent list (FatFS reads
// cluster by cluster, about 11 fps), and a frame is then one multi-block read per extent.
//
// SDMMC1 4-bit 25 MHz, polled reads with hardware flow control (the clock stops when the FIFO is full, so the
// audio interrupt can never cause an overrun). Reads land through the D-cache, so each frame buffer is cleaned
// to memory before the SPI DMA reads it.
#include "board.h"
#include "face.h"
#include <string.h>
#include <stdio.h>

static SD_HandleTypeDef hsd;
#define FRAME_BYTES 115200u
#define FRAME_SECT  (FRAME_BYTES / 512u)          // 225
#define REC_SECT_AV 232u
static uint8_t aud_sect[7 * 512] __attribute__((aligned(32)));
static uint8_t sect[512] __attribute__((aligned(32)));

#define MAX_EXT 96   // per clip (45 clips share DTCM, 52 KB); a freshly copied file is 1 extent
typedef struct { uint32_t f0, lba, n; } ext_t;
static ext_t ext[CLIP_COUNT][MAX_EXT] __attribute__((section(".noinit")));   // DTCM, CPU-only
static uint32_t n_ext[CLIP_COUNT];
// the three LINE files are multi-GB and a copy that is not done in one go (or onto a card with gaps) can leave
// them in well over 96 pieces; LINE2 at 100+ pieces was rejected on Dec 13. They get their own, much larger tables.
#define MAX_EXT_LINE 768
static ext_t ext_line[3][MAX_EXT_LINE] __attribute__((section(".noinit")));
static ext_t* ext_of(int c) { return (c >= CLIP_LINE1 && c <= CLIP_LINE3) ? ext_line[c - CLIP_LINE1] : ext[c]; }
static uint32_t ext_cap(int c) { return (c >= CLIP_LINE1 && c <= CLIP_LINE3) ? MAX_EXT_LINE : MAX_EXT; }

face_info_t face;
static bool card_ready = false;   // the card answered sd_init (raw access works)
static const char* const kName83[CLIP_FIXED] = {"REEL    BIN", "SING    BIN", "IDLE    BIN", "BOOT    BIN", "NOTICE  BIN",
  "GLANCE  BIN", "YAWN    BIN", "WAKE    BIN", "DROWSY  BIN", "SLEEP   BIN", "STARTLE BIN", "LINE1   BIN", "LINE2   BIN", "LINE3   BIN"};
static const char* const kNice[CLIP_FIXED]   = {"REEL.BIN", "SING.BIN", "IDLE.BIN", "BOOT.BIN", "NOTICE.BIN",
  "GLANCE.BIN", "YAWN.BIN", "WAKE.BIN", "DROWSY.BIN", "SLEEP.BIN", "STARTLE.BIN", "LINE1.BIN", "LINE2.BIN", "LINE3.BIN"};

static bool rd(uint32_t lba, uint8_t* buf, uint32_t n) {
  if (HAL_SD_ReadBlocks(&hsd, buf, lba, n, 1000) != HAL_OK) { face.read_errors++; return false; }
  uint32_t t0 = HAL_GetTick();
  while (HAL_SD_GetCardState(&hsd) != HAL_SD_CARD_TRANSFER) if (HAL_GetTick() - t0 > 500) { face.read_errors++; return false; }
  return true;
}
static inline uint16_t u16(const uint8_t* p) { return p[0] | (p[1] << 8); }
static inline uint32_t u32(const uint8_t* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24); }

static bool sd_init(void) {
  if (hsd.Instance) HAL_SD_DeInit(&hsd);
  __HAL_RCC_SDMMC1_FORCE_RESET(); __HAL_RCC_SDMMC1_RELEASE_RESET();
  memset(&hsd, 0, sizeof hsd);
  hsd.Instance = SDMMC1;
  hsd.Init.ClockEdge = SDMMC_CLOCK_EDGE_RISING;
  hsd.Init.ClockPowerSave = SDMMC_CLOCK_POWER_SAVE_DISABLE;
  hsd.Init.BusWide = SDMMC_BUS_WIDE_4B;
  hsd.Init.HardwareFlowControl = SDMMC_HARDWARE_FLOW_CONTROL_ENABLE;
  hsd.Init.ClockDiv = 2;                               // 100 MHz / (2*2) = 25 MHz
  return HAL_SD_Init(&hsd) == HAL_OK;
}

// FAT32 volume
static uint32_t part_lba, fat_lba, data_lba, spc, fat_cached = 0xFFFFFFFF;
static uint32_t fat_next(uint32_t cl) {
  uint32_t s = fat_lba + (cl * 4) / 512;
  if (s != fat_cached) { if (!rd(s, sect, 1)) return 0x0FFFFFFF; fat_cached = s; }
  return u32(&sect[(cl * 4) % 512]) & 0x0FFFFFFF;
}
static uint32_t cl_lba(uint32_t cl) { return data_lba + (cl - 2) * spc; }

static void add_name(const uint8_t* e) {
  if (face.n_names >= FACE_MAX_NAMES) return;
  char* d = face.names[face.n_names++]; int k = 0;
  for (int i = 0; i < 8 && e[i] != ' '; i++) d[k++] = e[i];
  if (e[8] != ' ') { d[k++] = '.'; for (int i = 8; i < 11 && e[i] != ' '; i++) d[k++] = e[i]; }
  d[k] = 0;
}

// Walk a file's cluster chain once into an extent list (runs of consecutive sectors).
static const char* map_extents(uint32_t first, uint32_t size, ext_t* x, uint32_t max, uint32_t* n_out) {
  uint32_t need = (size + 511) / 512, fs = 0, n = 0;
  for (uint32_t cl = first, guard = 0; cl >= 2 && cl < 0x0FFFFFF8 && fs < need && guard < 0x400000u; guard++) {
    uint32_t run = 1, nx;
    while ((nx = fat_next(cl + run - 1)) == cl + run && fs + run * spc < need) run++;
    if (n && x[n - 1].lba + x[n - 1].n == cl_lba(cl)) x[n - 1].n += run * spc;
    else { if (n >= max) return max > MAX_EXT ? "file in > 768 pieces (re-copy it)" : "file in > 96 pieces (re-copy it)";
           x[n].f0 = fs; x[n].lba = cl_lba(cl); x[n].n = run * spc; n++; }
    fs += run * spc;
    cl = nx;
  }
  if (fs < need) return "cluster chain shorter than the file";
  *n_out = n;
  return NULL;
}

static const char* map_clip(int c, uint32_t first, uint32_t size) {
  clip_t* cp = &face.clip[c];
  const uint32_t rec = cp->has_audio ? REC_SECT_AV : FRAME_SECT;
  cp->frames = size / (rec * 512u);
  if (!cp->frames) return "file is empty";
  uint32_t n = 0;
  const char* e = map_extents(first, size, ext_of(c), ext_cap(c), &n);
  if (e) return e;
  n_ext[c] = n; cp->extents = n; cp->ok = true;
  return NULL;
}

bool face_open(void) {
  memset(&face, 0, sizeof face);
  memset(n_ext, 0, sizeof n_ext); fat_cached = 0xFFFFFFFF;
  card_ready = false;
  if (!sd_init()) { face.fail = "no card / SD init failed"; return false; }
  card_ready = true;
  if (!rd(0, sect, 1)) { face.fail = "read sector 0 failed"; return false; }
  part_lba = 0;
  if (!(sect[0] == 0xEB || sect[0] == 0xE9)) {
    for (int i = 0; i < 4; i++) {
      const uint8_t* pe = &sect[446 + 16 * i];
      uint8_t ty = pe[4];
      if (ty == 0x0B || ty == 0x0C || ty == 0x0E || ty == 0x06) { part_lba = u32(&pe[8]); break; }
    }
    if (!part_lba) { face.fail = "no FAT partition in the MBR"; return false; }
    if (!rd(part_lba, sect, 1)) { face.fail = "read boot sector failed"; return false; }
  }
  if (u16(&sect[11]) != 512) { face.fail = "sector size not 512"; return false; }
  spc = sect[13];
  uint32_t rsv = u16(&sect[14]), nfat = sect[16], fatsz = u16(&sect[22]);
  if (fatsz != 0 || u32(&sect[36]) == 0) { face.fail = "card is not FAT32 (exFAT/FAT16?)"; return false; }
  fatsz = u32(&sect[36]);
  uint32_t root = u32(&sect[44]);
  const uint32_t fsinfo = u16(&sect[48]);
  fat_lba = part_lba + rsv;
  data_lba = fat_lba + nfat * fatsz;
  face.cluster_kb = spc / 2;
  face.free_mb = 0xFFFFFFFFu;   // FSInfo free-cluster hint (may be stale; only a hint)
  if (fsinfo && fsinfo != 0xFFFF && rd(part_lba + fsinfo, sect, 1) && u32(&sect[0]) == 0x41615252u && u32(&sect[484]) == 0x61417272u) {
    const uint32_t fc = u32(&sect[488]);
    if (fc != 0xFFFFFFFFu) face.free_mb = (uint32_t)((uint64_t)fc * spc / 2048u);
  }

  static uint32_t first[CLIP_COUNT], size[CLIP_COUNT];
  memset(first, 0, sizeof first); memset(size, 0, sizeof size);
  uint32_t sz_first = 0, sz_size = 0;
  for (uint32_t cl = root, guard = 0; cl >= 2 && cl < 0x0FFFFFF8 && guard < 4096; cl = fat_next(cl), guard++) {
    for (uint32_t s = 0; s < spc; s++) {
      static uint8_t dir[512] __attribute__((aligned(32)));
      if (!rd(cl_lba(cl) + s, dir, 1)) { face.fail = "root dir read failed"; return false; }
      for (int i = 0; i < 512; i += 32) {
        const uint8_t* e = &dir[i];
        if (e[0] == 0) goto dir_done;
        if (e[0] == 0xE5 || e[11] == 0x0F || (e[11] & 0x08)) continue;
        add_name(e);
        for (int c = 0; c < CLIP_FIXED; c++)
          if (!memcmp(e, kName83[c], 11)) { first[c] = ((uint32_t)u16(&e[20]) << 16) | u16(&e[26]); size[c] = u32(&e[28]); }
        if (e[0] == 'G' && (e[1] == 'L' || e[1] == 'R' || e[1] == 'F' || e[1] == 'E') && e[2] >= '0' && e[2] <= '9' &&
            e[3] >= '0' && e[3] <= '9' && !memcmp(&e[4], "    BIN", 7) && face.n_groove < MAX_GROOVE) {
          const int c = CLIP_G0 + face.n_groove++;
          first[c] = ((uint32_t)u16(&e[20]) << 16) | u16(&e[26]); size[c] = u32(&e[28]);
          clip_t* cp = &face.clip[c];
          memcpy(cp->nm, e, 4); memcpy(cp->nm + 4, ".BIN", 5); cp->name = cp->nm; cp->kind = (char)e[1];
          cp->has_audio = false; cp->fps = 23;
        }
        // a clip pack. Not a folder, not hidden, not a macOS "._NAME" shadow file (short name "_NAME~1.YPK"),
        // which a Mac leaves next to every file it copies onto a FAT card.
        if (!memcmp(e + 8, "YPK", 3) && !(e[11] & 0x12) && e[0] != '_' && face.n_packs < MAX_PACKS) {
          const int c = CLIP_PACK0 + face.n_packs++;
          first[c] = ((uint32_t)u16(&e[20]) << 16) | u16(&e[26]); size[c] = u32(&e[28]);
          clip_t* cp = &face.clip[c]; int k = 0;
          for (int q = 0; q < 8 && e[q] != ' '; q++) cp->nm[k++] = (char)e[q];
          memcpy(cp->nm + k, ".YPK", 5); cp->name = cp->nm; cp->has_audio = true; cp->fps = 30;
        }
        if (!memcmp(e, "YUNA    UPD", 11) && !(e[11] & 0x10)) { face.upd_first = ((uint32_t)u16(&e[20]) << 16) | u16(&e[26]); face.upd_size = u32(&e[28]); }
        if (!memcmp(e, "LINES   TXT", 11)) { face.txt_first = ((uint32_t)u16(&e[20]) << 16) | u16(&e[26]); face.txt_size = u32(&e[28]); }
        if (!memcmp(e, "SIZZLE  BIN", 11)) { sz_first = ((uint32_t)u16(&e[20]) << 16) | u16(&e[26]); sz_size = u32(&e[28]); }
      }
    }
  }
dir_done:
  face.clip[CLIP_REEL].has_audio = true;  face.clip[CLIP_REEL].fps = 30; face.clip[CLIP_REEL].name = kNice[CLIP_REEL];
  face.clip[CLIP_SING].has_audio = false; face.clip[CLIP_SING].fps = 23; face.clip[CLIP_SING].name = kNice[CLIP_SING];
  face.clip[CLIP_IDLE].has_audio = false; face.clip[CLIP_IDLE].fps = 30; face.clip[CLIP_IDLE].name = kNice[CLIP_IDLE];
  for (int c = CLIP_BOOT; c <= CLIP_STARTLE; c++) { face.clip[c].has_audio = false; face.clip[c].fps = 23; face.clip[c].name = kNice[c]; }
  for (int c = CLIP_LINE1; c <= CLIP_LINE3; c++) { face.clip[c].has_audio = true; face.clip[c].fps = 30; face.clip[c].name = kNice[c]; }
  if (!first[CLIP_REEL] && sz_first) {                 // fall back to SIZZLE.BIN (an early card's reel, no sound)
    first[CLIP_REEL] = sz_first; size[CLIP_REEL] = sz_size;
    face.clip[CLIP_REEL].has_audio = false; face.clip[CLIP_REEL].name = "SIZZLE.BIN";
  }
  for (int c = 0; c < CLIP_COUNT; c++) {
    if (c >= CLIP_G0 + face.n_groove && c < CLIP_PACK0) continue;
    if (c >= CLIP_PACK0 + face.n_packs) break;
    if (!first[c]) { face.clip[c].fail = "missing"; continue; }
    face.clip[c].fail = map_clip(c, first[c], size[c]);
    if (face.clip[c].ok) face.ok = true;
  }
  if (!face.ok) face.fail = "no REEL.BIN / SING.BIN / IDLE.BIN in the card's root";
  return face.ok;
}

// ── YUNA.UPD ──
static ext_t upd_ext[MAX_EXT];
static uint32_t upd_n_ext = 0;
bool face_upd_map(void) {
  upd_n_ext = 0;
  if (!face.upd_first || !face.upd_size) return false;
  return map_extents(face.upd_first, face.upd_size, upd_ext, MAX_EXT, &upd_n_ext) == NULL;
}
bool face_upd_read(uint32_t f, uint8_t* p, uint32_t left) {
  uint32_t e = 0;
  while (e < upd_n_ext && upd_ext[e].f0 + upd_ext[e].n <= f) e++;
  while (left) {
    if (e >= upd_n_ext) return false;
    uint32_t off = f - upd_ext[e].f0, n = upd_ext[e].n - off; if (n > left) n = left;
    if (!rd(upd_ext[e].lba + off, p, n) && (!sd_init() || !rd(upd_ext[e].lba + off, p, n))) return false;
    p += n * 512; f += n; left -= n; e++;
  }
  return true;
}

// ── raw block access (USB drive) ──
bool face_card_init(void) { card_ready = sd_init(); fat_cached = 0xFFFFFFFF; return card_ready; }
uint32_t face_card_blocks(void) {
  if (!card_ready || !hsd.Instance) return 0;
  HAL_SD_CardInfoTypeDef ci; HAL_SD_GetCardInfo(&hsd, &ci);
  return ci.LogBlockSize == 512 ? ci.LogBlockNbr : 0;
}
bool face_card_read(uint32_t lba, uint8_t* buf, uint32_t n) {
  if (!card_ready) return false;
  if (rd(lba, buf, n)) return true;
  return face_card_init() && rd(lba, buf, n);
}
bool face_card_write(uint32_t lba, const uint8_t* buf, uint32_t n) {
  if (!card_ready) return false;
  for (int attempt = 0; attempt < 2; attempt++) {
    if (attempt && !face_card_init()) return false;
    if (HAL_SD_WriteBlocks(&hsd, (uint8_t*)buf, lba, n, 2000) != HAL_OK) continue;
    uint32_t t0 = HAL_GetTick(); bool ok = true;
    while (HAL_SD_GetCardState(&hsd) != HAL_SD_CARD_TRANSFER) if (HAL_GetTick() - t0 > 2000) { ok = false; break; }
    if (ok) return true;
  }
  face.read_errors++;
  return false;
}

static bool read_sectors(int c, uint32_t f, uint8_t* p, uint32_t left) {
  const ext_t* x = ext_of(c); const uint32_t nx = n_ext[c];
  uint32_t e;
  { uint32_t lo = 0, hi = nx; while (hi - lo > 1) { uint32_t m = (lo + hi) / 2; if (x[m].f0 <= f) lo = m; else hi = m; } e = lo; }
  while (left) {
    if (e >= nx) return false;
    uint32_t off = f - x[e].f0, n = x[e].n - off; if (n > left) n = left;
    if (!rd(x[e].lba + off, p, n)) {
      if (!sd_init() || !rd(x[e].lba + off, p, n)) return false;   // one retry after re-initialising the card
    }
    p += n * 512; f += n; left -= n; e++;
  }
  return true;
}

// LINES.TXT (subtitles) — read once at load, sector by sector along its cluster chain.
int face_read_lines_txt(char* buf, int cap) {
  if (!face.txt_first || !face.txt_size) return 0;
  uint32_t left = face.txt_size < (uint32_t)cap ? face.txt_size : (uint32_t)cap, got = 0;
  for (uint32_t cl = face.txt_first, guard = 0; left && cl >= 2 && cl < 0x0FFFFFF8 && guard < 4096; cl = fat_next(cl), guard++) {
    for (uint32_t s = 0; s < spc && left; s++) {
      static uint8_t tb[512] __attribute__((aligned(32)));
      if (!rd(cl_lba(cl) + s, tb, 1)) return (int)got;
      const uint32_t n = left < 512u ? left : 512u;
      memcpy(buf + got, tb, n); got += n; left -= n;
    }
  }
  return (int)got;
}

// Frame i of clip c into buf (115,200 B, 32-byte aligned, cleaned for the SPI DMA); for a clip with sound,
// its 1,600 samples into audio (may be NULL).
bool face_read_frame(int c, uint32_t i, uint8_t* buf, int16_t* audio) {
  const clip_t* cp = &face.clip[c];
  if (!cp->ok) return false;
  const uint32_t f = i * (cp->has_audio ? REC_SECT_AV : FRAME_SECT);
  if (!read_sectors(c, f, buf, FRAME_SECT)) return false;
  SCB_CleanDCache_by_Addr((uint32_t*)buf, FRAME_BYTES);
  if (cp->has_audio && audio) {
    if (!read_sectors(c, f + FRAME_SECT, aud_sect, 7)) return false;
    memcpy(audio, aud_sect, FACE_AUDIO_SAMPLES * 2);
  }
  return true;
}

// just the 1,600 samples of record i (no picture) — lets the player keep the sound flowing when it is behind.
bool face_read_audio(int c, uint32_t i, int16_t* audio) {
  const clip_t* cp = &face.clip[c];
  if (!cp->ok || !cp->has_audio) return false;
  if (!read_sectors(c, i * REC_SECT_AV + FRAME_SECT, aud_sect, 7)) return false;
  memcpy(audio, aud_sect, FACE_AUDIO_SAMPLES * 2);
  return true;
}

// ---- live glitch layer, intensity from her singing voice (main.c computes amt 0..0.85 per displayed frame).
//      Horizontal tears: a few row bands shifted sideways, the strongest with a red/blue split. No brightness flashes:
//      every pixel shown is one of the frame's own pixels, so the effect stays within photosensitivity guidance.
static uint32_t gl_rng = 0x9E3779B9u;
static inline uint32_t gl_rand(void) { gl_rng ^= gl_rng << 13; gl_rng ^= gl_rng >> 17; gl_rng ^= gl_rng << 5; return gl_rng; }
void face_glitch(uint8_t* buf, float amt) {
  if (amt <= 0.02f) return;
  if (amt > 0.85f) amt = 0.85f;
  static uint16_t row[240];
  const int bands = (int)(amt * 7.0f + (gl_rand() & 1023) / 1024.0f);
  for (int b = 0; b < bands; b++) {
    const int h = 2 + (int)(gl_rand() % (uint32_t)(3 + (int)(amt * 24.0f)));
    const int y0 = (int)(gl_rand() % (uint32_t)(240 - h));
    int dx = 2 + (int)(gl_rand() % (uint32_t)(2 + (int)(amt * 36.0f)));
    if (gl_rand() & 1) dx = -dx;
    const int split = (amt > 0.4f && (gl_rand() % 3u) == 0) ? 1 + (int)(amt * 6.0f) : 0;
    for (int y = y0; y < y0 + h; y++) {
      uint16_t* r = (uint16_t*)(buf + y * 480);              // big-endian RGB565, 240 px a row
      for (int x = 0; x < 240; x++) row[x] = r[(x - dx + 480) % 240];
      if (split) {                                           // red from the left, blue from the right (swap-safe: both channels sit in the
        for (int x = 0; x < 240; x++) {                      // same big-endian halfword; work on the native value)
          const uint16_t pr = __REV16(row[(x + split) % 240]) , pb = __REV16(row[(x + 240 - split) % 240]), pc = __REV16(row[x]);
          const uint16_t v = (uint16_t)((pr & 0xF800) | (pc & 0x07E0) | (pb & 0x001F));
          r[x] = (uint16_t)__REV16(v);
        }
      } else memcpy(r, row, 480);
    }
  }
}

// ---- PERF gate accent. A magenta glow on the left and right edges (the PERF look's side bars),
//      strongest at the edge and fading inwards over 32 px (peak blend 90 %), plus a light magenta wash over the
//      whole frame (peak 18 %) so each gate reads as a pulse. amt 1 -> 0 over ACCENT_MS (main.c).
void face_accent(uint8_t* buf, float amt) {
  enum { ACC_W = 32 };
  const float ACC_EDGE = 0.90f, ACC_WASH = 0.18f;
  if (amt <= 0.f) return;
  if (amt > 1.f) amt = 1.f;
  uint16_t a8[240];
  for (int x = 0; x < 240; x++) {
    const int d = x < 120 ? x : 239 - x;                    // distance from the nearer edge
    float e = d < ACC_W ? ACC_EDGE * (float)(ACC_W - d) / (float)ACC_W : 0.f;
    e = e * e / ACC_EDGE;                                    // eased falloff: bright at the edge, soft inside
    const float w = ACC_WASH, f = e + w - e * w;             // edge glow over the wash
    a8[x] = (uint16_t)(amt * f * 256.0f);
  }
  for (int y = 0; y < 240; y++) {
    uint16_t* r = (uint16_t*)(buf + y * 480);              // big-endian RGB565
    for (int x = 0; x < 240; x++) {
      const uint16_t a = a8[x];
      if (!a) continue;
      const uint16_t v = __REV16(r[x]);
      uint32_t R = v >> 11, G = (v >> 5) & 63, B = v & 31;
      R += ((31u - R) * a) >> 8;  B += ((31u - B) * a) >> 8;  G -= (G * a) >> 8;   // toward magenta (31, 0, 31)
      r[x] = (uint16_t)__REV16((uint16_t)((R << 11) | (G << 5) | B));
    }
  }
}
