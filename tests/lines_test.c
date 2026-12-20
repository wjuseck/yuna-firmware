// Line numbering (load_lines / line_pick / line_at in src/lines.c, compiled as is) + the LINES.TXT parser (ytext.c).
// The Dec 13 case: LINE2.BIN on the card but rejected. Every playable line must keep its published number, so its
// subtitle (LINES.TXT entry with that number) is the right one.
#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <stdlib.h>
#include "face.h"
#include "ypack.h"
#include "ytext.h"
face_info_t face;
static uint8_t frame[115200];
uint8_t* const vb[2] = {frame, frame};
static uint32_t rng = 1; uint32_t rnd(void) { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return rng; }
// a LINE file's record 0: 'YLN1', count, then (start, records) per line. Line k of file f gets start = (f*1000 + k + 1)
static uint32_t counts[3] = {200, 200, 100};
bool face_read_frame(int c, uint32_t f, uint8_t* buf, int16_t* aud) {
  (void)f; (void)aud;
  const int fi = c - CLIP_LINE1; uint32_t* h = (uint32_t*)buf;
  h[0] = 0x314E4C59u; h[1] = counts[fi];
  for (uint32_t k = 0; k < counts[fi]; k++) { h[2 + 2 * k] = (uint32_t)(fi * 1000 + k + 1); h[3 + 2 * k] = 5; }
  return true;
}
#include "lines.h"
ybus_t* bus_get(void) { return NULL; }                 // alone: packs with conditions stay off
static int fails = 0, checks = 0;
#define CHECK(c, ...) do { checks++; if (!(c)) { fails++; if (fails < 20) { printf("FAIL: "); printf(__VA_ARGS__); printf("\n"); } } } while (0)
static int number_of(const line_t* l) {   // the published number this clip really is
  const int fi = l->clip - CLIP_LINE1; const int k = (int)l->start - fi * 1000 - 1;
  int base = 0; for (int i = 0; i < fi; i++) base += 200;   // the real card: 200 / 200 / 100
  return base + k + 1;
}
static void setup(int bad_mask, int missing_mask) {
  memset(&face, 0, sizeof face);
  for (int c = CLIP_LINE1; c <= CLIP_LINE3; c++) {
    const int k = c - CLIP_LINE1;
    face.clip[c].frames = 100000;
    if (missing_mask & (1 << k)) { face.clip[c].ok = false; face.clip[c].fail = "missing"; }
    else if (bad_mask & (1 << k)) { face.clip[c].ok = false; face.clip[c].fail = "file in > 768 pieces (re-copy it)"; }
    else face.clip[c].ok = true;
  }
  load_lines();
}
int main(void) {
  // LINES.TXT with the real card's format
  static char txt[40000]; int tl = sprintf(txt, "# header\n");
  for (int i = 1; i <= 500; i++) tl += sprintf(txt + tl, "%d\tline number %d\n", i, i);
  static char store[32768]; static uint16_t off[MAX_LINES];
  const int ns = yt_parse_lines(txt, tl, store, sizeof store, off, MAX_LINES);
  CHECK(ns == 500, "parsed %d subtitles", ns);
  for (int bad = 0; bad < 8; bad++) for (int miss = 0; miss < 8; miss++) {
    if (bad & miss) continue;
    setup(bad, miss);
    int want = 0; for (int k = 0; k < 3; k++) if (!((bad | miss) & (1 << k))) want += (int)counts[k];
    CHECK(n_lines == want, "bad %d miss %d: %d lines, want %d", bad, miss, n_lines, want);
    CHECK(lines_bad == bad, "bad %d miss %d: lines_bad %d", bad, miss, lines_bad);
    for (int i = 0; i < MAX_LINES; i++) {
      const line_t* l = line_at(i);
      if (!l) continue;
      const int num = number_of(l);
      CHECK(num == i + 1, "bad %d miss %d: slot %d holds line %d", bad, miss, i + 1, num);
      char want_t[40]; sprintf(want_t, "line number %d", num);
      CHECK(off[i] && !strcmp(store + off[i] - 1, want_t), "bad %d miss %d: slot %d subtitle '%s'", bad, miss, i + 1, off[i] ? store + off[i] - 1 : "-");
    }
    if (n_lines) for (int t = 0; t < 3000; t++) { const int i = line_pick(); CHECK(i >= 0 && line_at(i), "pick %d invalid (bad %d miss %d)", i, bad, miss); }
    else CHECK(line_pick() == -1, "no lines but pick != -1");
  }
  // the Dec 13 card exactly: LINE2 rejected -> lines 401-500 still show subtitles 401-500
  setup(2, 0);
  CHECK(line_at(200) == NULL && line_at(399) == NULL && line_at(400) != NULL && number_of(line_at(400)) == 401, "Dec 13 case");
  printf("lines_test: %d checks, %d failed\n", checks, fails);
  return fails ? 1 : 0;
}
