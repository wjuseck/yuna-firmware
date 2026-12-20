// Spoken lines: LINE1-3.BIN hold the 500 lines (record 0 of each file is an index: 'YLN1', count, then start record
// and length per line). Packs (*.YPK) add more lines, each pack with a condition (always, or when given band mates are
// on the bus) and a weight (the share of her beats it takes while the condition holds).
#include "lines.h"
#include "bus.h"
#include "ytext.h"
#include <string.h>

// ── spoken lines: LINE1-3.BIN, record 0 of each = 'YLN1', count, (start record, records) per line ──
#define LINE_NOREPEAT 25
line_t lines[MAX_LINES];   // indexed by line number - 1 (LINE1 = 1-200, LINE2 = 201-400, ...); n == 0 = missing
int n_lines = 0, n_slots = 0, cur_line = -1;   // n_lines = playable lines; n_slots = highest line number
uint8_t lines_bad = 0;   // bit k = LINE(k+1).BIN present but unusable (its lines are skipped, numbering kept)
#define LINES_PER_FILE 200               // build_pack.py fills each LINE file with 200 lines (the last one with the rest)
static int16_t l_recent[LINE_NOREPEAT]; static int l_nrec = 0, l_pos = 0;
// line numbers are fixed by file, so a LINE file that is missing or unreadable leaves a gap instead of sliding the
// later files' lines (and their subtitles) down. Dec 13: LINE2 was rejected and lines 401-500 showed the subtitles of
// 201-300. A file's line count comes from its own index; an unreadable file is taken as LINES_PER_FILE.
void load_lines(void) {
  n_lines = 0; n_slots = 0; lines_bad = 0;
  memset(lines, 0, sizeof lines);
  int base = 0;
  for (int c = CLIP_LINE1; c <= CLIP_LINE3; c++) {
    const int k = c - CLIP_LINE1;
    const bool present = !(face.clip[c].fail && !strcmp(face.clip[c].fail, "missing"));   // on the card at all
    if (!face.clip[c].ok || !face_read_frame(c, 0, vb[0], NULL)) { if (present) lines_bad |= (uint8_t)(1u << k); base += LINES_PER_FILE; continue; }
    const uint32_t* h = (const uint32_t*)vb[0];
    if (h[0] != 0x314E4C59u) { face.clip[c].fail = "no YLN1 index"; lines_bad |= (uint8_t)(1u << k); base += LINES_PER_FILE; continue; }
    uint32_t cnt = h[1]; if (cnt > 1000) cnt = 1000;                // the index fits easily in one frame's bytes
    for (uint32_t j = 0; j < cnt && base + (int)j < MAX_LINES; j++) {
      const uint32_t st0 = h[2 + 2 * j], n = h[3 + 2 * j];
      if (st0 && n && n < 65536 && st0 + n <= face.clip[c].frames) {
        lines[base + j] = (line_t){st0, (uint16_t)n, (uint8_t)c}; n_lines++;
        if (base + (int)j + 1 > n_slots) n_slots = base + (int)j + 1;
      }
    }
    base += (int)cnt;
  }
}
int line_pick(void) {             // random line, none of the last 25 played
  if (!n_lines || !n_slots) return -1;
  const int k = n_lines - 1 < l_nrec ? n_lines - 1 : l_nrec;
  int i = 0;
  for (int t = 0; t < 64; t++) {
    i = (int)(rnd() % (uint32_t)n_slots);
    if (!lines[i].n) { for (int s = 0; s < n_slots; s++) { i = (i + 1) % n_slots; if (lines[i].n) break; } }   // skip gaps
    bool seen = false;
    for (int j = 0; j < k; j++) if (l_recent[(l_pos - 1 - j + LINE_NOREPEAT) % LINE_NOREPEAT] == i) { seen = true; break; }
    if (!seen) break;
  }
  l_recent[l_pos] = (int16_t)i; l_pos = (l_pos + 1) % LINE_NOREPEAT; if (l_nrec < LINE_NOREPEAT) l_nrec++;
  return i;
}

// ── clip packs (*.YPK, ypack.h): extra lines, each pack with a condition (always / when a band mate is on the
//    bus) and a weight (% of her beats while the condition holds). Pack line k of all packs is "line" PK_BASE + k. ──
pack_t packs[MAX_PACKS];
int n_packs_ok = 0;
static line_t pk_lines[MAX_PK_LINES];
int n_pk_lines = 0;
char pk_sub_store[16384];
uint16_t pk_sub_off[MAX_PK_LINES];
const line_t* line_at(int i) {
  if (i >= 0 && i < n_slots && lines[i].n) return &lines[i];
  if (i >= PK_BASE && i < PK_BASE + n_pk_lines) return &pk_lines[i - PK_BASE];
  return NULL;
}
void load_packs(void) {
  n_packs_ok = 0; n_pk_lines = 0;
  memset(pk_sub_off, 0, sizeof pk_sub_off);
  uint32_t sub_used = 0;
  for (int k = 0; k < face.n_packs; k++) {
    const int c = CLIP_PACK0 + k;
    if (!face.clip[c].ok || !face_read_frame(c, 0, vb[0], NULL)) continue;
    pack_t* pk = &packs[n_packs_ok];
    const char* why = ypack_parse(vb[0], 115200, "YUNA", &pk->m);
    if (why) { face.clip[c].fail = why; face.clip[c].ok = false; continue; }
    const uint32_t* h = (const uint32_t*)vb[0];
    pk->first = (uint16_t)n_pk_lines; pk->n = 0; pk->last = -1; pk->clip = (uint8_t)c;
    for (uint32_t i = 0; i < h[1] && n_pk_lines < MAX_PK_LINES; i++) {
      const uint32_t st0 = h[2 + 2 * i], n = h[3 + 2 * i];
      if (!st0 || !n || n >= 65536 || st0 + n > face.clip[c].frames) continue;
      pk_lines[n_pk_lines] = (line_t){st0, (uint16_t)n, (uint8_t)c};
      // subtitles: line i of the pack's text = pack line i (numbering as in LINES.TXT)
      n_pk_lines++; pk->n++;
    }
    if (!pk->n) { face.clip[c].fail = "pack has no playable lines"; face.clip[c].ok = false; continue; }
    if (pk->m.text_len && sub_used < sizeof pk_sub_store) {
      static uint16_t tmp[MAX_PK_LINES];
      const int cnt = yt_parse_lines((const char*)vb[0] + pk->m.text_off, (int)pk->m.text_len, pk_sub_store + sub_used,
                                     (int)(sizeof pk_sub_store - sub_used), tmp, pk->n);
      uint32_t top = sub_used;
      for (int i = 0; cnt > 0 && i < pk->n; i++) if (tmp[i]) {
        pk_sub_off[pk->first + i] = (uint16_t)(tmp[i] + sub_used);
        const uint32_t e = sub_used + tmp[i] + (uint32_t)strlen(pk_sub_store + sub_used + tmp[i] - 1);
        if (e > top) top = e;
      }
      sub_used = top;
    }
    n_packs_ok++;
  }
}
bool model_on_bus(const char* model, void* ctx) { return ybus_model_present((const ybus_t*)ctx, model); }
int pack_active_count(void) {
  const ybus_t* b = bus_get(); int n = 0;
  for (int p = 0; p < n_packs_ok; p++) if (b ? ypack_active(&packs[p].m, model_on_bus, (void*)b) : packs[p].m.cond == YPK_ALWAYS) n++;
  return n;
}
// A pack line for this beat, or -1 (base lines). Each active pack takes its weight's share of the beats.
int pack_line_pick(void) {
  const ybus_t* b = bus_get();
  const uint32_t r = rnd() % 100u;
  uint32_t acc = 0;
  for (int p = 0; p < n_packs_ok; p++) {
    pack_t* pk = &packs[p];
    if (!(b ? ypack_active(&pk->m, model_on_bus, (void*)b) : pk->m.cond == YPK_ALWAYS)) continue;
    acc += pk->m.weight;
    if (r >= acc) continue;
    int i = (int)(rnd() % pk->n);
    if (pk->n > 1 && i == pk->last) i = (i + 1) % pk->n;      // never the same pack line twice in a row
    pk->last = (int16_t)i;
    return PK_BASE + pk->first + i;
  }
  return -1;
}
