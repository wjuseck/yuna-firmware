// Yuna: clip packs (*.YPK in the card's root). Pure logic, no HAL.
//
// A pack is a LINEn.BIN-format file (records of frame + 1,600 samples, record 0 = 'YLN1' index of lines) whose
// record 0 also carries a manifest at byte 4096 and, optionally, the lines' subtitles at byte 8192. So the existing
// player plays pack lines unchanged, and build_pack.py output becomes a pack with tools/make_pack.py.
//
// Manifest (little-endian, at offset 4096 of record 0):
//     0  u32  magic 'YPM1'
//     4  u16  manifest version (1)          6  u16  manifest length (bytes from offset 0)
//     8  char pack id[12] (ASCII, zero padded; the identity used on the bus)
//    20  u32  pack version
//    24  char product[8]  (the module that plays it: "YUNA")
//    32  u8   kind (1 = spoken lines)
//    33  u8   condition: 0 = always, 1 = when ANY listed model is present on the bus, 2 = when ALL are present
//    34  u8   number of models (0-4)
//    35  u8   weight, % of beats that come from this pack while its condition holds (1-100)
//    36  char models[4][8]
//    68  char title[24]
//    92  u32  flags (bit 0 = signed; checked when packs travel over the bus, which 1.0 does not do yet)
//    96  u32  subtitle text offset in record 0 (0 = none)     100 u32 subtitle text length
//   104  u8   content SHA-512[64]        168 u8 signature[64]       (reserved for bus transfers)
//   232  end (manifest length >= 232)
#pragma once
#include <stdint.h>
#include <stdbool.h>

#define YPACK_MANIFEST_OFF 4096u
#define YPACK_TEXT_MIN_OFF 8192u
#define YPACK_RECORD0_LEN  115200u     // bytes of record 0 the firmware reads (one frame's worth)
#define YPACK_MAGIC        0x314D5059u // 'YPM1'
enum { YPK_ALWAYS = 0, YPK_ANY = 1, YPK_ALL = 2 };

typedef struct {
  char     id[13], product[9], title[25];
  char     models[4][9]; uint8_t n_models;
  uint32_t version, flags, text_off, text_len;
  uint8_t  kind, cond, weight;
} ypack_manifest_t;

// rec0 = the first YPACK_RECORD0_LEN bytes of the pack. Returns NULL when fine, else why the pack is refused.
const char* ypack_parse(const uint8_t* rec0, uint32_t len, const char* my_product, ypack_manifest_t* m);
// Does the pack's condition hold, given a callback that says whether a model is on the bus?
bool ypack_active(const ypack_manifest_t* m, bool (*present)(const char* model, void* ctx), void* ctx);
