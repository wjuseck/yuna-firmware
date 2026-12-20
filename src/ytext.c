// Yuna: see ytext.h.
#include "ytext.h"
#include <string.h>
#include <math.h>
#include <stdio.h>

extern const uint8_t font8x16[95][16];

static inline uint16_t sw(uint16_t v) { return (uint16_t)((v >> 8) | (v << 8)); }
static inline uint16_t* px(uint8_t* fb, int x, int y) { return (uint16_t*)(fb + (y * YT_W + x) * 2); }

void yt_fill(uint8_t* fb, uint16_t c) {
  const uint16_t w = sw(c); uint16_t* p = (uint16_t*)fb;
  for (int i = 0; i < YT_W * YT_H; i++) p[i] = w;
}

void yt_rect(uint8_t* fb, int x, int y, int w, int h, uint16_t c) {
  const uint16_t v = sw(c);
  for (int j = y; j < y + h; j++) {
    if (j < 0 || j >= YT_H) continue;
    for (int i = x; i < x + w; i++) if (i >= 0 && i < YT_W) *px(fb, i, j) = v;
  }
}

static inline uint16_t scale565(uint16_t v, int k) {          // k 0..256
  const uint32_t r = ((v >> 11) & 31) * (uint32_t)k >> 8, g = ((v >> 5) & 63) * (uint32_t)k >> 8, b = (v & 31) * (uint32_t)k >> 8;
  return (uint16_t)((r << 11) | (g << 5) | b);
}
static inline uint16_t blend565(uint16_t a, uint16_t b, int k) {   // k of a, 256-k of b
  const int ra = (a >> 11) & 31, ga = (a >> 5) & 63, ba = a & 31, rb = (b >> 11) & 31, gb = (b >> 5) & 63, bb = b & 31;
  const int r = (ra * k + rb * (256 - k)) >> 8, g = (ga * k + gb * (256 - k)) >> 8, bl = (ba * k + bb * (256 - k)) >> 8;
  return (uint16_t)((r << 11) | (g << 5) | bl);
}

void yt_darken(uint8_t* fb, int x, int y, int w, int h, int keep) {
  if (keep >= 256) return;
  if (keep < 0) keep = 0;
  for (int j = y; j < y + h; j++) {
    if (j < 0 || j >= YT_H) continue;
    uint16_t* p = px(fb, 0, j);
    for (int i = x; i < x + w; i++) if (i >= 0 && i < YT_W) p[i] = sw(scale565(sw(p[i]), keep));
  }
}

int yt_text_w(const char* s, int scale) { return (int)strlen(s) * 8 * scale; }

int yt_text(uint8_t* fb, int x, int y, int scale, uint16_t fg, const char* s, int alpha) {
  if (alpha <= 0) return yt_text_w(s, scale);
  const uint16_t fw = sw(fg);
  int x0 = x;
  for (; *s; s++, x0 += 8 * scale) {
    unsigned ch = (unsigned char)*s; if (ch < 32 || ch > 126) ch = '?';
    if (ch == ' ') continue;
    const uint8_t* g = font8x16[ch - 32];
    for (int r = 0; r < 16; r++) {
      if (!g[r]) continue;
      for (int c = 0; c < 8; c++) {
        if (!(g[r] & (0x80 >> c))) continue;
        for (int dy = 0; dy < scale; dy++) {
          const int yy = y + r * scale + dy; if (yy < 0 || yy >= YT_H) continue;
          for (int dx = 0; dx < scale; dx++) {
            const int xx = x0 + c * scale + dx; if (xx < 0 || xx >= YT_W) continue;
            uint16_t* p = px(fb, xx, yy);
            *p = alpha >= 256 ? fw : sw(blend565(fg, sw(*p), alpha));
          }
        }
      }
    }
  }
  return x0 - x;
}

void yt_text_sh(uint8_t* fb, int x, int y, int scale, uint16_t fg, const char* s, int alpha) {
  yt_text(fb, x + scale, y + scale, scale, YT_BLACK, s, alpha);
  yt_text(fb, x, y, scale, fg, s, alpha);
}

extern const uint8_t fontaa12[95][144];
extern const uint8_t fontaa16[95][256];
int yt_aa_w(const char* s, int font) { return (int)strlen(s) * (font == YT_AA16 ? 16 : 12); }
int yt_aa(uint8_t* fb, int x, int y, int font, uint16_t fg, const char* s, int alpha) {
  const int W = font == YT_AA16 ? 16 : 12, H = font == YT_AA16 ? 32 : 24;
  if (alpha <= 0) return yt_aa_w(s, font);
  if (alpha > 256) alpha = 256;
  int x0 = x;
  for (; *s; s++, x0 += W) {
    unsigned ch = (unsigned char)*s; if (ch < 32 || ch > 126) ch = '?';
    if (ch == ' ') continue;
    const uint8_t* g = font == YT_AA16 ? fontaa16[ch - 32] : fontaa12[ch - 32];
    for (int r = 0; r < H; r++) {
      const int yy = y + r; if (yy < 0 || yy >= YT_H) continue;
      for (int c = 0; c < W; c++) {
        const uint8_t b = g[(r * W + c) >> 1];
        const int cov = (c & 1) ? (b & 15) : (b >> 4);
        if (!cov) continue;
        const int xx = x0 + c; if (xx < 0 || xx >= YT_W) continue;
        const int k = cov * 17 * alpha >> 8;            // 0..255
        uint16_t* p = px(fb, xx, yy);
        *p = k >= 255 ? sw(fg) : sw(blend565(fg, sw(*p), k));
      }
    }
  }
  return x0 - x;
}
void yt_aa_sh(uint8_t* fb, int x, int y, int font, uint16_t fg, const char* s, int alpha) {
  yt_aa(fb, x + 1, y + 2, font, YT_BLACK, s, alpha * 3 / 4);
  yt_aa(fb, x + 2, y + 1, font, YT_BLACK, s, alpha / 2);
  yt_aa(fb, x, y, font, fg, s, alpha);
}

int yt_wrap(const char* s, int cols, char rows[][YT_MAXCOLS + 1], int maxrows) {
  if (cols > YT_MAXCOLS) cols = YT_MAXCOLS;
  if (cols < 1) cols = 1;
  int n = 0, len = 0;
  char cur[YT_MAXCOLS + 1]; cur[0] = 0;
#define FLUSH() do { while (len && cur[len - 1] == ' ') len--; cur[len] = 0; if (len) { if (n < maxrows) strcpy(rows[n], cur); n++; } len = 0; cur[0] = 0; } while (0)
  while (*s) {
    while (*s == ' ') s++;
    if (!*s) break;
    int wl = 0; while (s[wl] && s[wl] != ' ') wl++;
    if (wl > cols) {                                       // a word longer than a row: split it
      if (len) FLUSH();
      while (wl > cols) { memcpy(cur, s, cols); len = cols; FLUSH(); s += cols; wl -= cols; }
      memcpy(cur, s, wl); len = wl; s += wl;
      continue;
    }
    if (len && len + 1 + wl > cols) FLUSH();
    if (len) cur[len++] = ' ';
    memcpy(cur + len, s, wl); len += wl; s += wl;
  }
  if (len) FLUSH();
#undef FLUSH
  return n;
}

int yt_sanitize(const char* in, int len, char* out, int cap) {
  int o = 0;
  const unsigned char* p = (const unsigned char*)in;
  for (int i = 0; i < len && o < cap - 1; ) {
    const unsigned char c = p[i];
    const char* rep = NULL; int skip = 1;
    if (c < 0x80) { static char one[2]; one[0] = (c < 32 || c == 127) ? ' ' : (char)c; one[1] = 0; rep = one; }
    else if (c == 0xE2 && i + 2 < len && p[i + 1] == 0x80) {
      skip = 3;
      switch (p[i + 2]) {
        case 0x98: case 0x99: case 0x9A: case 0x9B: rep = "'"; break;
        case 0x9C: case 0x9D: case 0x9E: case 0x9F: rep = "\""; break;
        case 0x90: case 0x91: case 0x92: case 0x93: case 0x94: case 0x95: rep = "-"; break;
        case 0xA6: rep = "..."; break;
        default: rep = ""; break;
      }
    } else if (c == 0xC2 && i + 1 < len && p[i + 1] == 0xA0) { rep = " "; skip = 2; }
    else {                                                 // any other multi-byte sequence: drop it whole
      skip = c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC0 ? 2 : 1; rep = "";
    }
    for (const char* r = rep; *r && o < cap - 1; r++) out[o++] = *r;
    i += skip;
  }
  while (o && out[o - 1] == ' ') o--;                      // trim both ends
  int st = 0; while (st < o && out[st] == ' ') st++;
  if (st) { memmove(out, out + st, o - st); o -= st; }
  out[o] = 0;
  return o;
}

int yt_parse_lines(const char* in, int len, char* store, int store_cap, uint16_t* off, int max_lines) {
  for (int i = 0; i < max_lines; i++) off[i] = 0;
  int used = 0, next = 1, count = 0;
  int i = 0;
  if (len >= 3 && (unsigned char)in[0] == 0xEF && (unsigned char)in[1] == 0xBB && (unsigned char)in[2] == 0xBF) i = 3;   // BOM
  while (i < len) {
    int e = i; while (e < len && in[e] != '\n') e++;
    int a = i, b = e; if (b > a && in[b - 1] == '\r') b--;
    i = e + 1;
    while (a < b && (in[a] == ' ' || in[a] == '\t')) a++;
    if (a >= b || in[a] == '#') continue;
    int num = -1, k = a, v = 0;
    while (k < b && in[k] >= '0' && in[k] <= '9' && k - a < 5) { v = v * 10 + (in[k] - '0'); k++; }
    if (k > a && k < b && (in[k] == '\t' || in[k] == ':')) { num = v; a = k + 1; }
    if (num < 0) num = next;
    next = num + 1;
    if (num < 1 || num > max_lines) continue;
    char tmp[512];
    const int n = yt_sanitize(in + a, b - a, tmp, sizeof tmp);
    if (!n || used + n + 1 > store_cap) continue;
    memcpy(store + used, tmp, n + 1);
    if (!off[num - 1]) count++;
    off[num - 1] = (uint16_t)(used + 1);
    used += n + 1;
  }
  return count;
}

bool yt_field_update(yt_field_t* f, const char* val, uint32_t now, uint32_t hold) {
  if (f->init && !strcmp(f->shown, val)) return false;
  if (f->init && now - f->t < hold) return false;          // held: the newest value shows when the hold ends
  strncpy(f->shown, val, sizeof f->shown - 1); f->shown[sizeof f->shown - 1] = 0;
  f->t = now; f->init = true;
  return true;
}

int yt_note_hyst(float hz, int* cur, float hyst) {
  if (!(hz >= 20.f)) { *cur = -1; return -1; }
  const float m = 69.f + 12.f * log2f(hz / 440.f);
  if (*cur < 0 || fabsf(m - (float)*cur) > hyst) *cur = (int)lroundf(m);
  return *cur;
}

void yt_note_name(int m, char* buf) {
  static const char* const n[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
  if (m < 0) { strcpy(buf, "--"); return; }
  sprintf(buf, "%s%d", n[m % 12], m / 12 - 1);
}

uint32_t yt_setrec_sum(const yt_setrec_t* r) {
  const uint32_t* w = (const uint32_t*)r; uint32_t s = 0x5A5A1234u;
  for (int i = 0; i < 7; i++) { s ^= w[i]; s = (s << 5) | (s >> 27); s += 0x9E3779B9u; }
  return s;
}

int yt_settings_scan(const yt_setrec_t* recs, int n, int* free_at) {
  int last = -1; uint32_t best = 0; *free_at = n;
  for (int i = 0; i < n; i++) {
    const yt_setrec_t* r = &recs[i];
    const uint32_t* w = (const uint32_t*)r; bool blank = true;
    for (int k = 0; k < 8; k++) if (w[k] != 0xFFFFFFFFu) { blank = false; break; }
    if (blank) { *free_at = i; break; }                    // records are appended: the first blank ends the log
    if (r->magic == YT_SET_MAGIC && r->sum == yt_setrec_sum(r) && (last < 0 || r->seq >= best)) { last = i; best = r->seq; }
  }
  return last;
}
