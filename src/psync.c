// PERF sync (see psync.h).
#include "psync.h"
#include <math.h>
#include <string.h>

static float clampf(float x, float lo, float hi) { return x < lo ? lo : (x > hi ? hi : x); }
static float med3(const float* h, int n) {
  if (n < 3) return h[n - 1];
  float a = h[0], b = h[1], c = h[2];
  if (a > b) { float t = a; a = b; b = t; }
  if (b > c) { b = c; }
  return a > b ? a : b;
}

void ps_reset(psync_t* p) {
  memset(p, 0, sizeof *p);
  p->speed = p->target = p->tempo_speed = 1.0f;
  p->ppbar = PS_BEATS_BAR; p->ppb = 1;
  p->seg_frames0 = -1.f;
}

static uint32_t grid(const psync_t* p) { return p->ppb; }               // pulses per beat (>= 1)

static void refold(psync_t* p, bool first) {          // octave fold with hysteresis
  const float rate = 1.0f / p->period_s;
  if (first) p->ppq24 = rate >= 16.0f;                // 4 PPQN would need 240 BPM to get here; 24 PPQN at 40 BPM does
  else if (p->ppq24 ? rate < 12.0f : rate > 20.0f) p->ppq24 = !p->ppq24;
  const float base = p->ppq24 ? rate / 24.0f : rate;  // beats (or pulses) per second before folding
  const float r = log2f(base / PS_REF_HZ);
  const int kr = (int)lroundf(r);
  if (first || fabsf(r - (float)p->k) > 0.62f) p->k = kr;  // change fold only when clearly past the boundary
  if (p->k > 6) p->k = 6;
  if (p->k < -6) p->k = -6;
  const float beat_hz = base / ldexpf(1.0f, p->k);
  const uint32_t unit = p->ppq24 ? 24u : 1u;
  if (p->k >= 0) { p->ppb = unit << p->k; p->ppbar = PS_BEATS_BAR * p->ppb; }
  else {                                                         // one pulse spans several beats
    const uint32_t bpp = 1u << (-p->k);
    p->ppb = unit >= bpp ? unit / bpp : 1u;
    p->ppbar = (PS_BEATS_BAR * unit) / bpp ? (PS_BEATS_BAR * unit) / bpp : 1u;
  }
  p->tempo_speed = clampf(powf(beat_hz / PS_REF_HZ, PS_TEMPO_GAIN), PS_SPEED_MIN, PS_SPEED_MAX);
}

float ps_bpm(const psync_t* p) { return p->locked ? 60.0f / p->period_s / ((p->ppq24 ? 24.0f : 1.0f) * ldexpf(1.0f, p->k)) : 0.0f; }
bool ps_on_downbeat(const psync_t* p) { return p->locked && (p->idx % p->ppbar) == 0; }
void ps_new_segment(psync_t* p) { p->retarget = true; p->cut = false; p->seg_frames0 = -1.f; }
bool ps_take_cut(psync_t* p) { const bool c = p->cut; p->cut = false; return c; }

// Called on a pulse. Picks the beat to end on and returns the speed that gets there.
static float steer(psync_t* p, float frames_left, uint32_t fps, float lo, float hi) {
  const float s_t = p->tempo_speed;
  const float T0 = frames_left / ((float)fps * s_t);          // seconds left at tempo speed
  const uint32_t g = grid(p);
  const uint32_t ph = p->idx % g;
  const uint32_t first = ph ? g - ph : g;                            // pulses to the next beat (not this one)
  float best_db = 0.f, err_db = 1e9f, best_b = 0.f, err_b = 1e9f;
  for (uint32_t n = 0; n < 512; n++) {
    const uint32_t q = first + n * g;                                 // pulses from now
    const float t = (float)q * p->period_s;
    const float s = frames_left / ((float)fps * t);
    if (s < lo) break;                                                // later beats are out of reach too
    if (s > hi) continue;
    const float e = fabsf(t - T0);
    if (((p->idx + q) % p->ppbar) == 0) { if (e < err_db) { err_db = e; best_db = t; } }
    else if (e < err_b) { err_b = e; best_b = t; }
  }
  if (best_db > 0.f) { p->n_steer_db++; return frames_left / ((float)fps * best_db); }
  if (best_b > 0.f)  { p->n_steer_beat++; return frames_left / ((float)fps * best_b); }
  return hi;                                   // no beat in reach: hurry to the last beat before the end (cut there)
}

float ps_step(psync_t* p, bool clk_present, uint32_t clk_pulses, float clk_period_s, float frames_left, uint32_t fps) {
  const uint32_t np = clk_pulses - p->last_pulses;
  p->last_pulses = clk_pulses;
  if (frames_left >= 0.f && p->seg_frames0 < 0.f) p->seg_frames0 = frames_left;
  const bool period_ok = clk_period_s > 0.005f && clk_period_s < 8.0f && fps && fps <= 120;
  if (!clk_present || !period_ok) {                                   // no clock: her own speed, gently
    if (!clk_present || p->locked) { p->locked = false; p->n_hist = 0; p->n_pulses_seen = 0; }
    if (clk_present) p->n_pulses_seen += np;                          // the first pulse has no period yet: still count it
    p->cut = false;
    p->speed += clampf(1.0f - p->speed, -0.02f, 0.02f);
    p->target = p->speed;
    return p->speed;
  }
  if (!np) return p->speed;                                           // between pulses: hold
  p->n_pulses_seen += np;
  if (p->n_hist < 3) p->p_hist[p->n_hist++] = clk_period_s;
  else { p->p_hist[0] = p->p_hist[1]; p->p_hist[1] = p->p_hist[2]; p->p_hist[2] = clk_period_s; }
  const float m = med3(p->p_hist, p->n_hist);
  if (!p->locked) {
    if (p->n_pulses_seen < 2) return p->speed;                        // need one full period first
    p->locked = true; p->period_s = m; p->idx = p->n_pulses_seen - 1; refold(p, true);   // idx 0 = the first pulse heard
  } else {
    // A real tempo change (> 20 %) is followed at once; anything smaller is jitter or drift, averaged over ~0.25 s of
    // pulses (a fast 24 PPQN clock with 1-2 ms of jitter would otherwise flip the beat grid).
    const float d = fabsf(m - p->period_s) / p->period_s;
    float a = p->period_s * (float)np / 0.5f; if (a > 0.3f) a = 0.3f;
    p->big_n = d > 0.20f ? p->big_n + 1 : 0;                          // a jump must hold for 2 pulses in a row
    p->period_s += (m - p->period_s) * (p->big_n >= 2 ? 1.0f : (d > 0.20f ? 0.f : a));
    p->idx += np;
    refold(p, false);
  }
  p->retarget = false;
  if (frames_left < 0.f) p->target = p->tempo_speed;
  else {
    const float lo = clampf(p->tempo_speed * (1.0f - PS_STEER), PS_SPEED_MIN, PS_SPEED_MAX);
    const float hi = clampf(p->tempo_speed * (1.0f + PS_STEER), PS_SPEED_MIN, PS_SPEED_MAX);
    const uint32_t g = grid(p);
    const bool on_beat = (p->idx % g) == 0;
    const float shown = p->seg_frames0 >= 0.f ? p->seg_frames0 - frames_left : 0.f;
    p->target = steer(p, frames_left, fps, lo, hi);
    if (on_beat && shown >= PS_MIN_SHOW) {
      // Project the next beat pulse by pulse (speed can only move PS_STEP_MAX a pulse). If the segment would end more
      // than ~1 frame before that beat even when slowing as hard as allowed, cut it here, on this beat.
      float sp = p->speed, used = 0.f;
      for (uint32_t i = 0; i < g; i++) {
        sp += clampf(lo - sp, -PS_STEP_MAX, PS_STEP_MAX);
        if (sp < lo) sp = lo;
        used += sp * (float)fps * p->period_s;
      }
      const float slack = 0.5f;                                         // half a frame (~20 ms) early is still on the beat
      if (used > frames_left + slack) { p->cut = true; p->n_cuts++; p->target = p->tempo_speed; }
    }
  }
  p->speed += clampf(p->target - p->speed, -PS_STEP_MAX, PS_STEP_MAX);
  p->speed = clampf(p->speed, PS_SPEED_MIN, PS_SPEED_MAX);
  return p->speed;
}
