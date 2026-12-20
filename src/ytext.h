// Yuna: text and simple drawing on 240x240 RGB565 frames in WIRE byte order (big-endian), plus the
// pure helpers behind the screen modes (word wrap, LINES.TXT parser, change throttle, note hysteresis, settings
// record scan). No HAL in here, so tests/screen_test.c compiles it on the host.
#pragma once
#include <stdint.h>
#include <stdbool.h>

#define YT_W 240
#define YT_H 240
#define YT_MAXCOLS 30                           // 1x font: 240 / 8

// colours are native RGB565; the functions swap them into wire order
#define YT_BLACK  0x0000
#define YT_WHITE  0xFFFF
#define YT_GREY   0x9CF3
#define YT_DKGREY 0x39E7
#define YT_PURPLE 0xB2DF
#define YT_YELLOW 0xFFE0
#define YT_RED    0xF800

void yt_fill(uint8_t* fb, uint16_t c);
void yt_rect(uint8_t* fb, int x, int y, int w, int h, uint16_t c);
void yt_darken(uint8_t* fb, int x, int y, int w, int h, int keep);          // keep 0..256 = brightness kept
int  yt_text(uint8_t* fb, int x, int y, int scale, uint16_t fg, const char* s, int alpha);   // alpha 0..256; returns px wide
void yt_text_sh(uint8_t* fb, int x, int y, int scale, uint16_t fg, const char* s, int alpha); // with a black drop shadow
int  yt_text_w(const char* s, int scale);
// Anti-aliased fonts (fontaa.c): YT_AA12 = 12x24 cells (subtitles, labels), YT_AA16 = 16x32 cells (big values)
enum { YT_AA12 = 0, YT_AA16 = 1 };
int  yt_aa(uint8_t* fb, int x, int y, int font, uint16_t fg, const char* s, int alpha);
void yt_aa_sh(uint8_t* fb, int x, int y, int font, uint16_t fg, const char* s, int alpha);   // with a soft black shadow
int  yt_aa_w(const char* s, int font);

// Word wrap into rows of at most `cols` characters. Long words are split. Returns the number of rows needed
// (may be more than maxrows; only the first maxrows are written).
int  yt_wrap(const char* s, int cols, char rows[][YT_MAXCOLS + 1], int maxrows);

// LINES.TXT: one spoken line per text line, in pack order. "N<TAB>text" or "N:text" sets the number explicitly
// (1-based); a line without a number takes the next one. '#' starts a comment line. UTF-8 smart quotes, dashes,
// ellipsis and non-breaking spaces become ASCII; other non-ASCII characters are dropped.
// off[i] = offset+1 of line i+1's text in store (0 = none). Returns the number of lines stored.
int  yt_parse_lines(const char* in, int len, char* store, int store_cap, uint16_t* off, int max_lines);
int  yt_sanitize(const char* in, int len, char* out, int cap);             // one line's worth; returns length

// Leading-edge throttle: a change shows at once; after that the field holds for `hold` ms before it can change
// again (a fast CV sweep is slowed, an occasional change is never delayed). Returns true when `shown` changed.
typedef struct { char shown[20]; uint32_t t; bool init; } yt_field_t;
bool yt_field_update(yt_field_t* f, const char* val, uint32_t now, uint32_t hold);

// Note with hysteresis: stays on the current note until the pitch is more than `hyst` semitones from it.
int  yt_note_hyst(float hz, int* cur, float hyst);                         // MIDI note, or -1 below 20 Hz
void yt_note_name(int midi, char* buf);                                     // "A3", "C#4", "--"

// Settings records: 32 bytes each, appended in a flash sector; the last valid one wins.
typedef struct { uint32_t magic, seq; uint8_t screen, r0, r1, r2; uint32_t r[4]; uint32_t sum; } yt_setrec_t;
#define YT_SET_MAGIC 0x31545359u                                            // 'YST1'
uint32_t yt_setrec_sum(const yt_setrec_t* r);
// Scans n records; returns the index of the last valid one (-1 none) and *free_at = first erased slot (n if full).
int  yt_settings_scan(const yt_setrec_t* recs, int n, int* free_at);
