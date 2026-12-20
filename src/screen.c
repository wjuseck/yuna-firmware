// Screen modes and everything drawn over or instead of her face: subtitles, knob labels, notices, the settings
// display, the scope, the power-on mode menu, and the status page.
#include "app.h"

const char* const kScrName[SCR_N] = {"Yuna", "Yuna + subtitles", "Display", "Scope", "Screen off"};
const char* const kScrKey[SCR_N]  = {"yuna", "subs", "display", "scope", "off"};
uint8_t scr_mode = SCR_YUNA;          // saved in flash; hold SHH at power-on to change it. The voice is the same in every
                                      // mode; in Display, Scope and Off she only sings (no spoken lines).
bool card_checked = false;            // the card has been looked at once (before that, no "no card" fallback)

// Card notice: when a LINE file is on the card but unusable, a short line at the top of her face for the first NOTE_MS
// after the card is read (face modes only), so a bad copy is seen at once instead of as odd subtitles.
char card_note[40];
uint32_t note_t0 = 0;
bool note_on = false;

// ════════════════ screen modes, display page, scope, knob labels, subtitles, card hot-plug ════════════════
#define HOLD_MS        250u     // a value shows at once, then holds this long before it can change again
#define LABEL_MS      1500u     // knob label on screen after the last turn
#define LABEL_FADE_MS  300u
#define SUB_MIN_MS    2000u     // a subtitle stays at least this long
#define SUB_CPS         15      // ... and long enough to read at 15 characters a second
#define SUB_COLS        19      // 12x24 font: 19 characters a row
#define SUB_ROWS         3      // rows per page; longer lines page through
#define KNOB_MOVE    0.015f     // a hand turn: the knob moved this far (1.5 % of its travel)
bool dbg_page = false, face_off_dbg = false;
bool disp_dirty = true;
static uint32_t disp_t = 0;
static uint8_t disp_jacks = 0xFF; static bool disp_shh = false, disp_glide = false, disp_card = true;
static yt_field_t f_voice, f_chord, f_vowel, f_pitch, f_glide, f_vib;
static int note_cur = -1;
static uint32_t val_t = 0;

static void glide_text(char* b) {
  const float ms = glide_ms_from_x(glide_x);
  if (ms <= 0.f) strcpy(b, "OFF"); else sprintf(b, "%.0f ms", ms);
}
static void vib_text(char* b) {
  const float c = vib_cents_from_x(vib_x);
  if (c <= 0.f) strcpy(b, "OFF"); else sprintf(b, "%.0f cents", c);
}
void values_update(uint32_t now) {        // the shown (throttled) values, shared by every screen
  if (now - val_t < 10) return;
  val_t = now;
  voice_status_t v; voice_get_status(&v);
  char p[20], g[20], vb_[20];
  yt_note_name(yt_note_hyst(v.pitch_hz, &note_cur, 0.6f), p);
  glide_text(g); vib_text(vb_);
  bool ch = false;
  ch |= yt_field_update(&f_voice, v.voice_name, now, HOLD_MS);
  ch |= yt_field_update(&f_chord, v.chord_name, now, HOLD_MS);
  ch |= yt_field_update(&f_vowel, v.vowel_name, now, HOLD_MS);
  ch |= yt_field_update(&f_pitch, p, now, HOLD_MS);
  ch |= yt_field_update(&f_glide, g, now, 0);
  ch |= yt_field_update(&f_vib, vb_, now, 0);
  const bool card = face.ok || !card_checked;
  if (st.jacks != disp_jacks || shushed != disp_shh || glide_mode != disp_glide || card != disp_card) {
    disp_jacks = st.jacks; disp_shh = shushed; disp_glide = glide_mode; disp_card = card; ch = true;
  }
  if (ch) disp_dirty = true;
}

// ── Display: four values, big, static. Every state is spelled out in words (never colour alone). ──
static void display_draw(uint8_t* fb) {
  yt_fill(fb, YT_BLACK);
  const bool ve = glide_mode && !(st.jacks & JACK_VOICE_CV);   // VOICE row shows vibrato while editing
  const char* lab[4] = {ve ? "VIBRATO" : "VOICE", "CHORD", "VOWEL", glide_mode ? "GLIDE" : "PITCH"};
  const char* val[4] = {ve ? f_vib.shown : f_voice.shown, f_chord.shown, f_vowel.shown, glide_mode ? f_glide.shown : f_pitch.shown};
  static const uint8_t cvbit[4] = {1u << 2, 1u << 0, 1u << 3, (1u << 1) | (1u << 6)};   // VOICE, HARM, VOWEL, PITCH + V/OCT
  for (int i = 0; i < 4; i++) {
    const int y = 4 + i * 58;
    yt_aa(fb, 10, y, YT_AA12, YT_GREY, lab[i], 256);
    if ((st.jacks & cvbit[i]) && !(i == 3 && glide_mode) && !(i == 0 && ve)) yt_aa(fb, 10 + 6 * 12, y, YT_AA12, YT_GREY, "~ CV", 256);
    yt_aa(fb, 10, y + 22, YT_AA16, YT_WHITE, val[i], 256);
  }
  if (rack_power_missing()) yt_aa(fb, YT_W - 10 - yt_aa_w("NO RACK POWER", YT_AA12), 4, YT_AA12, YT_YELLOW, "NO RACK POWER", 256);
  else if (shushed) yt_aa(fb, YT_W - 10 - yt_aa_w("MUTED", YT_AA12), 4, YT_AA12, YT_YELLOW, "MUTED", 256);
  if (card_checked && !face.ok && scr_mode <= SCR_SUBS) yt_aa(fb, YT_W - 10 - yt_aa_w("NO CARD", YT_AA12), 62, YT_AA12, YT_GREY, "NO CARD", 256);
}
void display_step(uint32_t now) {
  if (!disp_dirty || lcd_dma_busy() || now - disp_t < 40) return;
  display_draw(vb[0]);
  SCB_CleanDCache_by_Addr((uint32_t*)vb[0], 115200);
  if (lcd_frame_dma(vb[0])) { disp_dirty = false; disp_t = now; }
}

// ── Scope: her output, locked to her pitch so a held note stands still. Two periods across the screen.
// look: phosphor trails (each frame fades the one before it instead of clearing), a faint violet grid, and a
//    trace with a soft glow whose colour runs violet -> pink -> gold with height and slowly drifts along the line, so a
//    held drone still shimmers. It brightens with her level and flashes on each new gate or clock note. ──
extern int16_t scope_ring[4096];
extern volatile uint32_t scope_head;
static int scope_buf = 0;
static uint32_t scope_t = 0, scope_drawn_t = 0, scope_onsets = 0;
static int scope_flash = 0;                                    // 0..256, set on a new note, decays per frame
static uint8_t scope_pal[64][3];                               // violet -> pink -> gold
static bool scope_pal_ok = false;
static void scope_pal_init(void) {
  static const uint8_t k[4][3] = {{110, 70, 255}, {200, 80, 230}, {255, 95, 160}, {245, 200, 90}};
  for (int i = 0; i < 64; i++) {
    const int seg = i * 3 / 64, f = (i * 3 * 256 / 64) - seg * 256;
    for (int c = 0; c < 3; c++) scope_pal[i][c] = (uint8_t)(k[seg][c] + ((k[seg + 1][c] - k[seg][c]) * f) / 256);
  }
  scope_pal_ok = true;
}
// add (r,g,b) scaled by a/256 onto pixel (x,y), saturating. Frames are RGB565 in wire (big-endian) order.
static inline void scope_add(uint8_t* fb, int x, int y, const uint8_t* rgb, int a) {
  if ((unsigned)x >= 240u || (unsigned)y >= 240u || a <= 0) return;
  uint8_t* q = fb + (y * 240 + x) * 2;
  const uint16_t c = (uint16_t)(q[0] << 8 | q[1]);
  int r = ((c >> 11) & 31) << 3, g = ((c >> 5) & 63) << 2, b = (c & 31) << 3;
  r += (rgb[0] * a) >> 8; g += (rgb[1] * a) >> 8; b += (rgb[2] * a) >> 8;
  r = r > 255 ? 255 : r; g = g > 255 ? 255 : g; b = b > 255 ? 255 : b;
  const uint16_t o = (uint16_t)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
  q[0] = (uint8_t)(o >> 8); q[1] = (uint8_t)o;
}
static void scope_draw(uint8_t* fb, uint32_t now) {
  voice_status_t v; voice_get_status(&v);
  if (!scope_pal_ok) scope_pal_init();
  static int16_t s[2048];
  const uint32_t h = scope_head;
  for (int i = 0; i < 2048; i++) s[i] = scope_ring[(h - 2048u + (uint32_t)i) & 4095u];
  int per = v.pitch_hz > 20.f ? (int)(48000.f / v.pitch_hz) : 480;
  if (per < 40) per = 40;
  if (per > 900) per = 900;
  const int win = 2 * per;                                     // samples across the 240 columns
  int start = 2048 - win - 1;                                  // newest window, then step back to a rising zero crossing
  for (int k = 0; k < per && start - k > 1; k++) {
    const int i = start - k;
    if (s[i - 1] < -400 && s[i] >= 0) { start = i; break; }
  }
  // phosphor: fade what this buffer held (two frames ago) instead of clearing; a fresh entry clears
  if (now - scope_drawn_t > 200) yt_fill(fb, YT_BLACK); else yt_darken(fb, 0, 0, 240, 240, 120);
  scope_drawn_t = now;
  // a new gate/clock note flashes the trace and grid
  if (v.onsets != scope_onsets) { scope_flash = 256; scope_onsets = v.onsets; }
  const int fl = scope_flash; scope_flash = scope_flash * 3 / 4;
  // grid: dotted verticals every 30 px, three horizontals, the centre a little brighter
  static const uint8_t gcol[3] = {60, 30, 110};
  const int ga = 95 + fl / 5;
  for (int gx = 30; gx < 240; gx += 30) for (int y = 2; y < 238; y += 4) scope_add(fb, gx, y, gcol, ga);
  for (int x = 0; x < 240; x += 2) { scope_add(fb, x, 60, gcol, ga); scope_add(fb, x, 180, gcol, ga); scope_add(fb, x, 120, gcol, ga + 60); }
  // trace brightness follows her level (dim when quiet, never invisible), plus the note flash
  int lvl = (int)(v.level * 900.f); if (lvl > 256) lvl = 256;
  const int core = 150 + lvl / 3 + fl / 3, glow = 40 + lvl / 6 + fl / 4;
  const int drift = (int)((now / 45u) & 63u);                  // colour slowly walks along the line
  int py = -1;
  for (int x = 0; x < 240; x++) {
    const int i = start + x * win / 240;
    int y = 120 - (s[i] * 108) / 32768; if (y < 6) y = 6; if (y > 233) y = 233;
    if (py < 0) py = y;
    const int a = py < y ? py : y, b = py < y ? y : py;
    int hgt = (y > 120 ? y - 120 : 120 - y) * 48 / 108;        // 0 at the centre line, 48 at full swing
    const uint8_t* c = scope_pal[(hgt + (x / 6) + drift) & 63];
    for (int yy = a; yy <= b + 1; yy++) {
      scope_add(fb, x, yy, c, core);                            // core
      scope_add(fb, x - 1, yy, c, glow); scope_add(fb, x + 1, yy, c, glow);
      scope_add(fb, x, yy - 2, c, glow / 2); scope_add(fb, x, yy + 3, c, glow / 2);
    }
    py = y;
  }
  // labels: note in gold, voice and chord small underneath; shadows keep them readable over the trails
  char nb[8]; yt_note_name(note_cur, nb);
  yt_rect(fb, 0, 0, 240, 30, YT_BLACK);
  yt_aa(fb, 8, 3, YT_AA12, 0xFE6B, nb, 256);
  yt_aa(fb, 8 + yt_aa_w(nb, YT_AA12) + 12, 3, YT_AA12, YT_GREY, f_voice.shown, 200);
  if (shushed) yt_aa(fb, YT_W - 8 - yt_aa_w("MUTED", YT_AA12), 3, YT_AA12, YT_YELLOW, "MUTED", 256);
}
void scope_step(uint32_t now) {
  if (lcd_dma_busy() || now - scope_t < 33) return;            // ~30 fps
  scope_buf ^= 1;
  scope_draw(vb[scope_buf], now);
  SCB_CleanDCache_by_Addr((uint32_t*)vb[scope_buf], 115200);
  if (lcd_frame_dma(vb[scope_buf])) scope_t = now;
}

// ── Knob labels (Yuna + subtitles): a hand turn on HARM / PITCH / VOICE / VOWEL shows its value at the top for
//    1.5 s. A channel with its CV jack patched never pops a label: knob and CV are summed in hardware, so a moving
//    CV would look like a hand. Glide edit shows GLIDE for as long as it lasts. ──
static int lab_ch = -1; static uint32_t lab_t = 0; static float lab_ref[4]; static bool lab_init = false;
static uint8_t lab_jacks = 0;
void label_track(uint32_t now) {
  static const uint8_t cvbit[4] = {1u << 0, 1u << 1, 1u << 2, 1u << 3};   // HARM, PITCH, VOICE, VOWEL
  if (!lab_init || st.jacks != lab_jacks) {                    // start, or a cable in/out: re-anchor, don't pop
    for (int c = 0; c < 4; c++) lab_ref[c] = g_knob[c];
    lab_init = true; lab_jacks = st.jacks;
  }
  for (int c = 0; c < 4; c++) {
    if (st.jacks & cvbit[c]) { lab_ref[c] = g_knob[c]; continue; }
    if (fabsf(g_knob[c] - lab_ref[c]) > KNOB_MOVE) { lab_ref[c] = g_knob[c]; lab_ch = c; lab_t = now; }
  }
  if (glide_mode) { lab_ch = edit_last ? 5 : 4; lab_t = now; }
}

// ── Subtitles: LINES.TXT on the card, line N = the Nth spoken line in pack order ──
static char sub_store[32768];
static uint16_t sub_off[MAX_LINES];
int n_subs = 0;
int sub_line = -1, sub_nrows = 0;
static uint32_t sub_t0 = 0, sub_total = 0;
static char sub_rows[24][YT_MAXCOLS + 1];
void load_subs(void) {
  n_subs = 0;
  if (!face.ok) return;
  const int n = face_read_lines_txt((char*)vb[1], 115200);    // vb[1] is free until the video starts
  if (n > 0) n_subs = yt_parse_lines((const char*)vb[1], n, sub_store, sizeof sub_store, sub_off, MAX_LINES);
}
void sub_start(int i) {
  sub_line = -1;
  const line_t* l = line_at(i);
  if (!l) return;
  const char* t;
  if (i >= PK_BASE) { if (!pk_sub_off[i - PK_BASE]) return; t = pk_sub_store + pk_sub_off[i - PK_BASE] - 1; }
  else { if (!sub_off[i]) return; t = sub_store + sub_off[i] - 1; }
  sub_nrows = yt_wrap(t, SUB_COLS, sub_rows, 24); if (sub_nrows > 24) sub_nrows = 24;
  if (!sub_nrows) return;
  uint32_t ms = l->n * 1000u / 30u;
  const uint32_t rd = (uint32_t)strlen(t) * 1000u / SUB_CPS;
  if (ms < rd) ms = rd;
  if (ms < SUB_MIN_MS) ms = SUB_MIN_MS;
  sub_line = i; sub_t0 = HAL_GetTick(); sub_total = ms;
}

// Draws the label and the subtitle onto a frame (wire order). Returns true if it changed the frame.
bool overlay_draw(uint8_t* fb, uint32_t now) {
  bool drew = false;
  if (rack_power_missing()) {                   // USB power only: say why the knobs and the sound do nothing
    yt_darken(fb, 0, 0, YT_W, 56, 70);
    yt_aa_sh(fb, (YT_W - yt_aa_w("No rack power", YT_AA12)) / 2, 4, YT_AA12, YT_YELLOW, "No rack power", 256);
    yt_aa_sh(fb, (YT_W - yt_aa_w("USB: updates only", YT_AA12)) / 2, 28, YT_AA12, YT_GREY, "USB: updates only", 256);
    return true;                                // nothing else is worth drawing: there is no sound to subtitle
  }
  if (note_on) {   // card notice (top bar)
    if (now - note_t0 >= NOTE_MS) note_on = false;
    else { yt_darken(fb, 0, 0, YT_W, 34, 70); yt_aa_sh(fb, (YT_W - yt_aa_w(card_note, YT_AA12)) / 2, 5, YT_AA12, YT_YELLOW, card_note, 256); drew = true; }
  }
  if (lab_ch >= 0) {
    const uint32_t age = now - lab_t;
    if (age >= LABEL_MS + LABEL_FADE_MS) lab_ch = -1;
    else {
      const int a = age < LABEL_MS ? 256 : (int)(256u * (LABEL_MS + LABEL_FADE_MS - age) / LABEL_FADE_MS);
      static const char* const kLab[6] = {"CHORD", "PITCH", "VOICE", "VOWEL", "GLIDE", "VIBRATO"};
      const char* val = lab_ch == 0 ? f_chord.shown : lab_ch == 1 ? f_pitch.shown : lab_ch == 2 ? f_voice.shown :
                        lab_ch == 3 ? f_vowel.shown : lab_ch == 4 ? f_glide.shown : f_vib.shown;
      yt_darken(fb, 0, 0, YT_W, 60, 256 - a * 150 / 256);
      yt_aa_sh(fb, 10, 2, YT_AA12, YT_GREY, kLab[lab_ch], a);
      yt_aa_sh(fb, 10, 24, YT_AA16, YT_WHITE, val, a);
      drew = true;
    }
  }
  if (sub_line >= 0) {
    const uint32_t age = now - sub_t0;
    if (age >= sub_total || shushed || st.chatperf) sub_line = -1;   // over, or SHH / PERF cut the line short
    else {
      const int pages = (sub_nrows + SUB_ROWS - 1) / SUB_ROWS;
      int pg = (int)(age * (uint32_t)pages / sub_total); if (pg >= pages) pg = pages - 1;
      const int r0 = pg * SUB_ROWS, nr = sub_nrows - r0 < SUB_ROWS ? sub_nrows - r0 : SUB_ROWS;
      const int bh = nr * 26 + 12, by = YT_H - bh;
      yt_darken(fb, 0, by, YT_W, bh, 90);
      for (int r = 0; r < nr; r++) {
        const char* t = sub_rows[r0 + r];
        yt_aa_sh(fb, (YT_W - yt_aa_w(t, YT_AA12)) / 2, by + 5 + r * 26, YT_AA12, YT_WHITE, t, 256);
      }
      drew = true;
    }
  }
  return drew;
}

// ── Power-on screen: the mode being chosen, and the list (the chosen one marked with ">", not by colour) ──
void splash_show(uint8_t m, bool holding) {
  uint8_t* fb = vb[0];
  while (lcd_dma_busy()) {}
  yt_fill(fb, YT_BLACK);
  yt_aa(fb, (YT_W - yt_aa_w("SCREEN", YT_AA12)) / 2, 8, YT_AA12, YT_GREY, "SCREEN", 256);
  char rows[3][YT_MAXCOLS + 1];
  const int n = yt_wrap(kScrName[m], 14, rows, 3);
  for (int r = 0; r < n && r < 2; r++) yt_aa(fb, (YT_W - yt_aa_w(rows[r], YT_AA16)) / 2, 34 + r * 34, YT_AA16, YT_WHITE, rows[r], 256);
  for (int i = 0; i < SCR_N; i++) {
    char b[32]; sprintf(b, "%s %s", i == m ? ">" : " ", kScrName[i]);
    yt_aa(fb, 18, 98 + i * 21, YT_AA12, i == m ? YT_WHITE : YT_GREY, b, 256);
  }
  const char* hint = holding ? "let go of SHH" : "hold SHH at boot";
  yt_aa(fb, (YT_W - yt_aa_w(hint, YT_AA12)) / 2, 214, YT_AA12, YT_GREY, hint, 256);
  SCB_CleanDCache_by_Addr((uint32_t*)fb, 115200);
  HAL_GPIO_WritePin(LCD_BL_PORT, LCD_BL_PIN, GPIO_PIN_SET);
  lcd_frame_dma(fb);
}

// Start or stop whatever the mode (and the card) calls for.
void screen_apply(void) {
  const bool want_video = scr_mode <= SCR_SUBS && face.ok && !face_off_dbg;
  if (!want_video && video_on) video_stop();
  while (lcd_dma_busy()) {}
  HAL_GPIO_WritePin(LCD_BL_PORT, LCD_BL_PIN, scr_mode == SCR_OFF ? GPIO_PIN_RESET : GPIO_PIN_SET);
  if (want_video && !video_on) video_start();
  disp_dirty = true; lcd_dirty_mode = true; lab_ch = -1; sub_line = -1;
}

#define LM 2   // status text starts 2 columns (16 px) in from the left
// Status page: only shown when the card cannot be read (or the face is switched off with 'f').
void draw(void) {
  voice_status_t v; voice_get_status(&v);
  char nb[8];
  const uint16_t bg = C_BLACK;
  lcd_fill(bg);
  lcd_printf(LM, 0, C_PURPLE, bg, "YUNA  v%s", g_ver);
  lcd_printf(LM, 1, C_GREY, bg, "rev 4.x  %s%s", g_clock_on_hsi ? "HSI! " : "", rack_power_missing() ? "NO RACK POWER" : "");
  const bool sing = st.chatperf && !shushed;
  lcd_printf(LM, 3, sing ? C_GREEN : C_YELLOW, bg, "%s%s  %s", st.chatperf ? "PERF" : "CHAT", shushed ? " +SHH" : "",
             sing ? "singing" : "quiet");
  lcd_printf(LM, 5, C_WHITE, bg, "VOICE  %s", v.voice_name);
  lcd_printf(LM, 6, C_WHITE, bg, "HARM   %s", v.chord_name);
  lcd_printf(LM, 7, C_WHITE, bg, "VOWEL  %s", v.vowel_name);
  lcd_printf(LM, 8, C_WHITE, bg, "PITCH  %s  %.0f Hz", note_name(v.pitch_hz, nb), v.pitch_hz);
  lcd_printf(LM, 10, C_CYAN, bg, "GATE   %s", v.gate_live ? "following" : "free drone");
  lcd_printf(LM, 11, C_CYAN, bg, "CLOCK  %s", v.clk_present ? "running" : "--");
  char jk[9]; for (int i = 0; i < 8; i++) jk[i] = (st.jacks >> i) & 1 ? '1' + i : '.'; jk[8] = 0;
  lcd_printf(LM, 12, C_CYAN, bg, "JACKS  %s", jk);
  // output level bar
  int w = (int)(v.level * 600.f); if (w > 200) w = 200;
  lcd_rect(LM * 8, 14 * 16 + 2, w, 10, C_GREEN);
  lcd_printf(LM, 13, C_GREY, bg, "OUT level       cpu %2.0f%%", v.cpu_pct);
  if (!face.ok) lcd_printf(LM, 2, C_RED, bg, "card: %s", face.fail ? face.fail : "?");
  else if (lines_bad) lcd_printf(LM, 2, C_RED, bg, "card: LINE%d.BIN bad, re-copy", (lines_bad & 1) ? 1 : (lines_bad & 2) ? 2 : 3);
  lcd_flush();
}
