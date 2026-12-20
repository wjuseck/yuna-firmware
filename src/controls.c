// Controls: the four knobs (each summed with its CV jack in hardware), V/OCT, GATE and CLOCK go to the voice; the SHH
// button, and the glide / vibrato edit it opens when held; the CHAT/PERF lever decides whether she sings.
#include "app.h"

bool boot_hold = false;               // SHH was held at power-on: the button is ignored until it is released
float g_knob[5];                      // knob + CV readings 0..1, for the knob labels

// ── controls: ADC + jacks -> voice. Called from the main loop AND from inside lcd_flush (via usb_poll),
//    so a screen redraw never freezes the knobs. ──
// glide mode: hold SHH 2 s (light blinks) -> PITCH sets the glide; tap SHH (or 10 s untouched) to leave.
//   PITCH is frozen while in glide mode and after it, until the knob is turned back past its old spot (pickup).
#define GLIDE_HOLD_MS     2000u
#define GLIDE_TIMEOUT_MS 10000u
#define GLIDE_MOVE        0.02f     // knob must move this far from where it was before glide follows it
bool  glide_mode = false;
static bool  glide_moved = false;
float glide_x = 0.5f;        // 0..1 knob scale; noon = default 60 ms
static float glide_ref = 0.f;       // PITCH reading when glide mode started
static uint32_t glide_touch_t = 0;
bool  pitch_hold = false;    // PITCH frozen (glide mode, then pickup)
static float pitch_held = 0.f;
static float pitch_raw = 0.f;       // last mapped PITCH reading (0..1)
float glide_ms_from_x(float x) { return x < 0.04f ? 0.f : 240.f * x * x; }   // 0 -> off (2 ms floor), noon 60, full 240
// vibrato: in the same mode, VOICE sets her vibrato depth (VOICE is frozen meanwhile, then picks up like PITCH).
float vib_x = 0.5f;          // 0..1 knob scale; noon = the default 12 cents
static float vib_ref = 0.f;
static bool  vib_moved = false;
static bool  voice_hold = false;    // VOICE frozen (vibrato edit, then pickup)
static float voice_held = 0.f;
static float voice_raw = 0.f;
int   edit_last = 0;         // 0 = glide, 1 = vibrato: what the light and the screen show
float vib_cents_from_x(float x) { return x < 0.04f ? 0.f : 48.f * x * x; }   // 0 -> off, noon 12, full 48 cents

#define KNOB_LO 0.02f
#define KNOB_HI 0.98f
// Rack power. On USB power alone the digital side runs (updates, the card as a drive), but the analog section is off:
// its op-amps run on the rack's +-12 V. Then every knob channel sits a few counts above zero whatever the knob says and
// V/OCT floats high. With rack power a knob turned fully left reads exactly 0, and an unpatched V/OCT reads ~2,600.
// The board has no sense line for +-12 V, so this pattern is the test: all four knob channels in NOPWR_KNOB_LO..HI
// and V/OCT above NOPWR_VOCT for 1.5 s. One reading outside clears it at once.
#define NOPWR_KNOB_LO   8u
#define NOPWR_KNOB_HI 800u
#define NOPWR_VOCT   3800u
#define NOPWR_MS     1500u
static bool nopwr = false;
static uint32_t nopwr_since = 0;
static void rack_power_track(uint32_t now) {
  bool look = st.adc[4] > NOPWR_VOCT;
  for (int i = 0; i < 4 && look; i++) look = st.adc[i] >= NOPWR_KNOB_LO && st.adc[i] <= NOPWR_KNOB_HI;
  if (!look) { nopwr = false; nopwr_since = 0; return; }
  if (!nopwr_since) nopwr_since = now | 1u;
  else if (now - nopwr_since >= NOPWR_MS) nopwr = true;
}
bool rack_power_missing(void) { return nopwr; }

static uint32_t t_ctl;
void controls_poll(void) {
  uint32_t now = HAL_GetTick();
  if (now == t_ctl) return;                       // at most once per ms
  t_ctl = now;
  adc_poll();
  inputs_poll();
  float k[5];
  // the 9 mm knob pots only change output over ~240 of their 300 degrees (Nov 2 bench), and some pots never
  // quite reach 0 / full scale (residual resistance). Map the four knob channels (knob + attenuverted CV) from
  // KNOB_LO..KNOB_HI to 0..1 so both ends of every range - first/last voice, chord OFF, VOWEL RAW, PITCH extremes -
  // are always reached. V/OCT (channel 4) stays exact.
  for (int i = 0; i < 5; i++) {
    float x = st.adc[i] * (1.0f / 65535.0f);
    if (i < 4) { x = (x - KNOB_LO) * (1.0f / (KNOB_HI - KNOB_LO)); if (x < 0.f) x = 0.f; if (x > 1.f) x = 1.f; }
    k[i] = x;
  }
  rack_power_track(now);
  // glide mode and PITCH pickup
  for (int i = 0; i < 5; i++) g_knob[i] = k[i];
  const float prev_raw = pitch_raw;
  pitch_raw = k[1];
  if (glide_mode) {
    if (!glide_moved && fabsf(k[1] - glide_ref) > GLIDE_MOVE) glide_moved = true;
    if (glide_moved && fabsf(k[1] - glide_x) > 0.004f) { glide_x = k[1]; glide_touch_t = now; edit_last = 0; voice_set_glide(glide_ms_from_x(glide_x)); }
  } else if (pitch_hold) {
    if (fabsf(k[1] - pitch_held) < 0.015f ||                        // knob is back at the frozen pitch,
        (prev_raw - pitch_held) * (k[1] - pitch_held) < 0.f)         // or swept past it between two reads
      pitch_hold = false;                                            // -> hand PITCH back
  }
  if (pitch_hold) k[1] = pitch_held;
  const float prev_vraw = voice_raw;   // VOICE sets vibrato in the same mode
  voice_raw = k[2];
  if (glide_mode) {
    if (!(st.jacks & JACK_VOICE_CV)) {
      if (!vib_moved && fabsf(k[2] - vib_ref) > GLIDE_MOVE) vib_moved = true;
      if (vib_moved && fabsf(k[2] - vib_x) > 0.004f) { vib_x = k[2]; glide_touch_t = now; edit_last = 1; voice_set_vibrato(vib_cents_from_x(vib_x)); }
    }
  } else if (voice_hold) {
    if (fabsf(k[2] - voice_held) < 0.015f || (prev_vraw - voice_held) * (k[2] - voice_held) < 0.f) voice_hold = false;
  }
  if (voice_hold) k[2] = voice_held;
  voice_set_controls(k, st.jacks);
}
void usb_poll(void) { tud_task(); controls_poll(); }

// ── panel state ──
bool shushed = false;                      // SHH latch: comes up OFF
bool shh_last = false;
static uint32_t shh_t = 0;
bool lcd_dirty_mode = true;

void panel_logic(void) {
  // SHH: a tap toggles the latch on RELEASE. Held 2 s -> glide mode (no toggle). A press while in glide
  // mode only leaves glide mode. With PITCH CV patched a long hold is just a tap.
  static uint32_t down_t = 0;
  static bool consumed = false;                   // this press must not toggle SHH when released
  uint32_t now = HAL_GetTick();
  if (boot_hold) { shh_last = st.shh; shh_t = now; consumed = true; }   // the power-on hold picks the screen mode
  else if (st.shh != shh_last && now - shh_t > 30) {
    shh_t = now; shh_last = st.shh;
    if (st.shh) {                                  // press
      down_t = now; consumed = false;
      if (glide_mode) { glide_mode = false; consumed = true; }   // pitch stays held until pickup
    } else {                                       // release
      if (!consumed) { shushed = !shushed; lcd_dirty_mode = true; }
      consumed = false;
    }
  }
  if (st.shh && !consumed && !glide_mode && now - down_t >= GLIDE_HOLD_MS && !(st.jacks & JACK_PITCH_CV)) {
    glide_mode = true; glide_moved = false; consumed = true;
    glide_ref = pitch_raw; glide_touch_t = now;
    if (!pitch_hold) { pitch_hold = true; pitch_held = pitch_raw; }
    vib_ref = voice_raw; vib_moved = false; edit_last = 0;
    if (!voice_hold && !(st.jacks & JACK_VOICE_CV)) { voice_hold = true; voice_held = voice_raw; }
  }
  if (glide_mode && !st.shh && now - glide_touch_t > GLIDE_TIMEOUT_MS) glide_mode = false;   // forgotten: time out
  bool led = shushed;
  if (glide_mode) {                                // blink: slow at none, faster with more (whichever was turned last)
    const uint32_t half = 450u - (uint32_t)(380.f * (edit_last ? vib_x : glide_x));
    led = ((now / half) & 1u) != 0;
  }
  HAL_GPIO_WritePin(SHH_LED_PORT, SHH_LED_PIN, led ? GPIO_PIN_SET : GPIO_PIN_RESET);
  const bool perf = st.chatperf;                  // lever to GND = PERF (confirmed on board 1, Oct 31)
  const bool sing_only = scr_mode >= SCR_DISPLAY || (card_checked && !face.ok && msc_owner() != MSC_HOST);   // no face, no lines: she sings (not while the card is lent to a computer)
  voice_set_mode((perf || sing_only) && !shushed);
  reel_set_audible(!perf && !shushed && !sing_only);   // CHAT: the reel's own lines are heard; PERF: she sings instead
}
