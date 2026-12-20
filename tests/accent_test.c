// v0.9.5: face_accent (extracted unmodified from src/face.c by the Makefile) on real-format frames.
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
static inline uint16_t __REV16(uint16_t v) { return (uint16_t)((v >> 8) | (v << 8)); }
#include "build/accent.c"
static int fails = 0, checks = 0;
#define CHECK(c, ...) do { checks++; if (!(c)) { fails++; if (fails < 20) { printf("FAIL: "); printf(__VA_ARGS__); printf("\n"); } } } while (0)
static uint16_t px(const uint8_t* b, int x, int y) { const uint16_t* r = (const uint16_t*)(b + y * 480); return __REV16(r[x]); }
static double dist(uint16_t v) { int R = v >> 11, G = (v >> 5) & 63, B = v & 31; return (31 - R) / 31.0 + G / 63.0 + (31 - B) / 31.0; }
int main(void) {
  static uint8_t a[115200], b[115200];
  srand(7);
  double edge_sum = 0, mid_sum = 0; int edge_n = 0, mid_n = 0;
  for (int t = 0; t < 200; t++) {
    for (int i = 0; i < 115200; i++) a[i] = (uint8_t)rand();
    memcpy(b, a, sizeof a);
    const float amt = (t % 20) / 19.0f * 1.2f - 0.1f;       // includes <0 and >1
    face_accent(b, amt);
    for (int y = 0; y < 240; y++) for (int x = 0; x < 240; x++) {
      const uint16_t o = px(a, x, y), n = px(b, x, y);
      if (amt <= 0.f) { CHECK(o == n, "pixel (%d,%d) changed at amt %.2f", x, y, amt); continue; }
      const int oR = o >> 11, oG = (o >> 5) & 63, oB = o & 31, nR = n >> 11, nG = (n >> 5) & 63, nB = n & 31;
      CHECK(nR >= oR && nB >= oB && nG <= oG, "(%d,%d) not moving toward magenta: %04x -> %04x", x, y, o, n);
      // the face stays visible: even at the edge the blend leaves >= 8 % of the original distance to magenta
      CHECK((31 - nR) * 100 >= (31 - oR) * 7 - 100 && nG * 100 >= oG * 7 - 100, "(%d,%d) blend too strong", x, y);
      // the centre only gets the light wash (<= 18 %)
      if (x >= 40 && x < 200) CHECK((31 - nR) * 100 >= (31 - oR) * 81 - 100 && nG * 100 >= oG * 81 - 100, "(%d,%d) centre wash too strong", x, y);
      if (amt >= 1.0f && dist(o) > 1.0) {
        const double moved = 1.0 - dist(n) / dist(o);
        if (x < 2 || x > 237) { edge_sum += moved; edge_n++; }
        if (x >= 100 && x < 140) { mid_sum += moved; mid_n++; }
      }
    }
    // left/right symmetric
    if (amt > 0) for (int y = 0; y < 240; y += 17) for (int x = 0; x < 120; x++) {
      const uint16_t o1 = px(a, x, y), o2 = px(a, 239 - x, y);
      if (o1 == o2) CHECK(px(b, x, y) == px(b, 239 - x, y), "asymmetric at x=%d", x);
    }
  }
  const double e = edge_sum / edge_n, m = mid_sum / mid_n;
  CHECK(e > 0.80, "edge glow too weak at full amount (%.2f)", e);
  CHECK(m > 0.12 && m < 0.20, "centre wash %.2f outside 12-20 %%", m);
  printf("accent: %d checks, %d failed (full amount: edge moves %.0f%% toward magenta, centre %.0f%%)\n", checks, fails, e * 100, m * 100);
  return fails ? 1 : 0;
}
