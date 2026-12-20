#pragma once
#include <stdint.h>
#include <stdbool.h>
#define FACE_MAX_NAMES 12
#define MAX_GROOVE 32   // PERF segments GLnn/GRnn/GFnn/GEnn.BIN
#define MAX_PACKS  8   // clip packs *.YPK in the root (ypack.h)
// companion clips (BOOT..SLEEP 23 fps frames; LINE1-3 = spoken lines, <=200 per file (FAT32 4 GB cap), REEL record format + index record 0)
enum { CLIP_REEL = 0, CLIP_SING, CLIP_IDLE, CLIP_BOOT, CLIP_NOTICE, CLIP_GLANCE, CLIP_YAWN, CLIP_WAKE, CLIP_DROWSY,
       CLIP_SLEEP, CLIP_STARTLE, CLIP_LINE1, CLIP_LINE2, CLIP_LINE3, CLIP_FIXED, CLIP_G0 = CLIP_FIXED, CLIP_PACK0 = CLIP_G0 + MAX_GROOVE,
       CLIP_COUNT = CLIP_PACK0 + MAX_PACKS };
typedef struct {
  bool ok, has_audio; const char* name; const char* fail;
  char kind;                                             // groove: 'L' side-left, 'R' side-right, 'F' front, 'E' front eye contact
  char nm[13];
  uint32_t frames, extents, fps;
} clip_t;
typedef struct {
  bool ok; const char* fail;
  clip_t clip[CLIP_COUNT];
  uint32_t cluster_kb, read_errors;
  int n_groove;                                          // groove clips found: CLIP_G0 .. CLIP_G0 + n_groove - 1
  int n_names; char names[FACE_MAX_NAMES][13];
  uint32_t txt_first, txt_size;   // LINES.TXT (subtitles), 0 = not on the card
  int n_packs;   // packs found: CLIP_PACK0 .. CLIP_PACK0 + n_packs - 1
  uint32_t upd_first, upd_size;   // YUNA.UPD (firmware update), 0 = none
  uint32_t free_mb;   // free space from FSInfo (0xFFFFFFFF = unknown)
} face_info_t;
extern face_info_t face;
#define FACE_AUDIO_SAMPLES 1600                          // REEL.BIN: 30 fps x 1600 = 48 kHz
bool face_open(void);                                    // mount the card, find and map the clips
bool face_read_frame(int clip, uint32_t i, uint8_t* buf, int16_t* audio);
bool face_read_audio(int clip, uint32_t i, int16_t* audio);
int  face_read_lines_txt(char* buf, int cap);   // LINES.TXT into buf; returns bytes read (0 = none)
void face_glitch(uint8_t* buf, float amt);
void face_accent(uint8_t* buf, float amt);   // PERF gate accent (side-edge glow), amt 0..1
// — YUNA.UPD: map it (call after face_open) and read sectors of it (s = file sector, n sectors into buf)
bool face_upd_map(void);
bool face_upd_read(uint32_t s, uint8_t* buf, uint32_t n);
// — raw card access for the USB drive (the caller makes sure nothing else is reading the card)
bool     face_card_init(void);                           // (re)initialise the card without mounting the file system
uint32_t face_card_blocks(void);                         // 512-byte blocks, 0 = no card
bool     face_card_read(uint32_t lba, uint8_t* buf, uint32_t n);
bool     face_card_write(uint32_t lba, const uint8_t* buf, uint32_t n);   // audio-reactive tears, amt 0..0.85   // sound only (catch-up when the picture is behind)
