// Yuna: clip pack manifest (see ypack.h). No HAL.
#include "ypack.h"
#include <string.h>

static uint16_t rd16(const uint8_t* p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static uint32_t rd32(const uint8_t* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24); }

// copy a fixed-width ASCII field; refuse control and non-ASCII bytes before the zero padding
static bool field(char* dst, const uint8_t* src, int n) {
  int i = 0;
  for (; i < n && src[i]; i++) { if (src[i] < 0x20 || src[i] > 0x7E) return false; dst[i] = (char)src[i]; }
  for (int k = i; k < n; k++) if (src[k]) return false;      // nothing after the terminator
  dst[i] = 0;
  return true;
}

const char* ypack_parse(const uint8_t* r, uint32_t len, const char* my_product, ypack_manifest_t* m) {
  memset(m, 0, sizeof *m);
  if (!r || len < YPACK_MANIFEST_OFF + 232u) return "record 0 too short";
  if (rd32(r) != 0x314E4C59u) return "no YLN1 index";
  const uint8_t* p = r + YPACK_MANIFEST_OFF;
  if (rd32(p) != YPACK_MAGIC) return "no manifest";
  if (rd16(p + 4) != 1) return "manifest version not supported";
  if (rd16(p + 6) < 232u) return "manifest too short";
  if (!field(m->id, p + 8, 12) || !m->id[0]) return "bad pack id";
  m->version = rd32(p + 20);
  if (!field(m->product, p + 24, 8)) return "bad product";
  if (strncmp(m->product, my_product, 8) != 0) return "pack is for another module";
  m->kind = p[32]; m->cond = p[33]; m->n_models = p[34]; m->weight = p[35];
  if (m->kind != 1) return "unknown pack kind";
  if (m->cond > YPK_ALL) return "unknown condition";
  if (m->n_models > 4) return "too many models";
  if (m->cond != YPK_ALWAYS && m->n_models == 0) return "condition without models";
  if (m->weight < 1 || m->weight > 100) return "weight out of range";
  for (int i = 0; i < m->n_models; i++) if (!field(m->models[i], p + 36 + 8 * i, 8) || !m->models[i][0]) return "bad model name";
  if (!field(m->title, p + 68, 24)) return "bad title";
  m->flags = rd32(p + 92); m->text_off = rd32(p + 96); m->text_len = rd32(p + 100);
  if (m->text_off || m->text_len) {
    if (m->text_off < YPACK_TEXT_MIN_OFF || m->text_off > len || m->text_len > len - m->text_off) return "subtitle text out of range";
  }
  // the YLN1 index must end before the manifest
  const uint32_t cnt = rd32(r + 4);
  if (cnt == 0 || 8u + 8u * (uint64_t)cnt > YPACK_MANIFEST_OFF) return "index count out of range";
  return 0;
}

bool ypack_active(const ypack_manifest_t* m, bool (*present)(const char* model, void* ctx), void* ctx) {
  if (m->cond == YPK_ALWAYS) return true;
  int hit = 0;
  for (int i = 0; i < m->n_models; i++) if (present(m->models[i], ctx)) hit++;
  return m->cond == YPK_ANY ? hit > 0 : hit == m->n_models;
}
