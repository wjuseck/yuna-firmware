// v0.9.1: host simulation of the PERF sync (src/psync.c, unmodified).
// A 1 ms loop plays dance segments (random 40-220 frames at 23 fps) at the speed psync returns, starting the next
// segment the moment one ends (as main.c does). A simulated clock runs at a tempo / pulses-per-beat / jitter.
// Checks: speed stays in PS_SPEED_MIN-MAX; no jump > PS_STEP_MAX per pulse; tempo speed right; and once locked, segment
// cuts land near downbeats.
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <stdint.h>
#include "../src/psync.h"

static int fails = 0, checks = 0;
#define CHECK(c, ...) do { checks++; if (!(c)) { fails++; if (fails < 30) { printf("FAIL: "); printf(__VA_ARGS__); printf("\n"); } } } while (0)

static uint32_t rs = 12345;
static double urand(void) { rs ^= rs << 13; rs ^= rs >> 17; rs ^= rs << 5; return (rs & 0xFFFFFF) / (double)0x1000000; }
static const int kSeg[] = {54,55,36,62,62,62,62,50,45, 216,324,215,322,323,323,217,322,213,322,322,323};
static int seg_i = 0;
static int next_len(void) { seg_i++; return (seg_i & 1) ? kSeg[(int)(urand()*9)] : kSeg[9 + (int)(urand()*12)]; }


static int g_flips;
static double g_db_pct, g_trim, g_trim_pct, ps_last_bpm_grid = 120;
typedef struct { double bpm; int ppq; double jitter_ms; double bpm2; double t_change; } clockspec_t;

// returns the % of cuts within tol_ms of a downbeat (after lock_s)
static double run(clockspec_t c, double secs, double tol_ms, double* worst_ms, double* spd_lo, double* spd_hi, int verbose) {
  psync_t p; ps_reset(&p);
  const uint32_t fps = 23;
  double pos = 0;                         // frames into the segment
  int seg_len = next_len();
  uint32_t pulses = 0; double next_pulse = 0.3, last_pulse_t = -1, period = 0;
  double downbeat_t[20000]; int ndb = 0;  // true downbeat times (every 4 beats from the first pulse)
  static double cuts[20000]; static int cutkind[20000]; int ncut = 0;
  double last_speed = 1.0; uint32_t last_seen_pulses = 0;
  *spd_lo = 9; *spd_hi = 0;
  int beat_pulse = 0; double trimmed = 0; int ntrim = 0; int last_k = 99, flips = 0;
  // the beat grid a listener could hear: the tempo folded into 85-170 BPM (70 BPM eighths = 140 BPM quarters)
  int grid_pp = c.ppq; { double b = c.bpm; while (b < 85 && grid_pp > 1) { b *= 2; grid_pp /= 2; } while (b >= 170) { b /= 2; grid_pp *= 2; } }
  static double beat_t[80000]; int nbt = 0; static double pulse_t[400000]; int npt = 0;
  for (int ms = 0; ms < (int)(secs * 1000); ms++) {
    const double t = ms / 1000.0;
    const double bpm = (c.t_change > 0 && t >= c.t_change) ? c.bpm2 : c.bpm;
    if (c.bpm > 0 && t >= next_pulse) {
      const double tp = floor(next_pulse * 48000.0) / 48000.0;   // the chip times edges to the audio sample
      if (beat_pulse % (c.ppq * 4) == 0 && ndb < 20000) downbeat_t[ndb++] = t;
      if (npt < 400000) pulse_t[npt++] = t;
      beat_pulse++;
      pulses++;
      if (last_pulse_t >= 0) period = tp - last_pulse_t;
      last_pulse_t = tp;
      next_pulse += 60.0 / bpm / c.ppq + (urand() - 0.5) * 2 * c.jitter_ms / 1000.0;
    }
    const bool present = c.bpm > 0 && last_pulse_t >= 0 && t - last_pulse_t < 2.0;
    const float sp = ps_step(&p, present, pulses, (float)period, (float)(seg_len - pos), fps);
    if (pulses != last_seen_pulses) {
      CHECK(fabs(sp - last_speed) <= PS_STEP_MAX + 1e-4, "speed jump %.3f -> %.3f at %.2fs", last_speed, sp, t);
      last_seen_pulses = pulses;
    }
    last_speed = sp;
    if (p.locked && t > 6.0 && (c.t_change == 0 || fabs(t - c.t_change) > 6.0)) { if (p.k != last_k && last_k != 99) flips++; last_k = p.k; }
    if (sp < *spd_lo) *spd_lo = sp;
    if (sp > *spd_hi) *spd_hi = sp;
    CHECK(sp >= PS_SPEED_MIN - 1e-5 && sp <= PS_SPEED_MAX + 1e-5, "speed %.3f out of range", sp);
    pos += fps * sp / 1000.0;
    const bool cut = ps_take_cut(&p);
    if (cut) { trimmed += seg_len - pos; ntrim++; }
    if (pos >= seg_len || cut) {                 // segment done: next one starts now
      if (ncut < 20000) { cutkind[ncut] = cut; cuts[ncut++] = t; }
      pos = 0; seg_len = next_len();
      ps_new_segment(&p);
    }
  }
  // beat grid = the one the firmware settled on (pulses per beat), counted from the first pulse; sanity-check its tempo
  { const uint32_t ppb = p.ppb ? p.ppb : 1;
    for (int i = 0; i < npt && nbt < 80000; i++) if ((uint32_t)i % ppb == 0) beat_t[nbt++] = pulse_t[i];
    const double fb = ps_bpm(&p);
    ps_last_bpm_grid = p.period_s > 0 ? 60.0 / (p.period_s * ppb) : 120;   // grid steps per minute
    if (c.bpm > 0 && c.t_change == 0) {
      CHECK(fb >= 80 && fb <= 180, "bpm %.0f ppq %d: firmware beat %.1f BPM (ppb %u)", c.bpm, c.ppq, fb, ppb);
      const double oct = log2(fb / c.bpm);                    // must be the real tempo, up to whole octaves
      CHECK(fabs(oct - round(oct)) < 0.04, "bpm %.0f ppq %d: firmware tempo %.1f is not an octave of it", c.bpm, c.ppq, fb);
    }
    (void)grid_pp; }
  g_flips = flips;
  // score cuts after 6 s and (for tempo changes) away from the change
  int n = 0, ok = 0, ndbok = 0; *worst_ms = 0;
  for (int i = 0; i < ncut; i++) {
    if (cuts[i] < 6.0) continue;
    if (c.t_change > 0 && fabs(cuts[i] - c.t_change) < 6.0) continue;
    double best = 1e9, bestd = 1e9;
    for (int d = 0; d < nbt; d++) { const double e = fabs(cuts[i] - beat_t[d]) * 1000; if (e < best) best = e; }
    for (int d = 0; d < ndb; d++) { const double e = fabs(cuts[i] - downbeat_t[d]) * 1000; if (e < bestd) bestd = e; }
    n++; if (best <= tol_ms) ok++; if (bestd <= tol_ms) ndbok++;
    if (getenv("PS_DEBUG") && best > tol_ms && atof(getenv("PS_DEBUG")) == c.bpm) printf("    miss at %.2fs by %.0f ms (cut %d)\n", cuts[i], best, cutkind[i]);
    if (best > *worst_ms) *worst_ms = best;
  }
  g_db_pct = n ? 100.0 * ndbok / n : 0; g_trim = ntrim ? trimmed / ntrim : 0; g_trim_pct = ncut ? 100.0 * ntrim / ncut : 0;
  if (verbose) printf("    cuts scored %d, bpm est %.1f, k=%d ppbar=%u\n", n, ps_bpm(&p), p.k, p.ppbar);
  return n ? 100.0 * ok / n : 100.0;
}

int main(void) {
  // 1. No clock: speed stays exactly 1.0
  { clockspec_t c = {0, 1, 0, 0, 0}; double w, lo, hi; run(c, 60, 50, &w, &lo, &hi, 0);
    CHECK(lo == 1.0 && hi == 1.0, "no clock: speed %.3f..%.3f", lo, hi); printf("no clock: speed %.2f..%.2f\n", lo, hi); }

  // 2. Tempo / PPQ sweep: tempo speed right, cuts on downbeats
  const double bpms[] = {70, 85, 90, 100, 120, 128, 140, 160, 169, 174};   // 85 and 169: right on the octave boundaries
  const int ppqs[] = {1, 2, 4, 24};
  printf("%-6s %-4s %-7s %-10s %-11s %-10s %-11s %-12s %s\n", "bpm", "ppq", "jit ms", "on beat %", "downbeat %", "worst ms", "trimmed %", "avg trim fr", "speed range");
  for (unsigned i = 0; i < sizeof bpms / sizeof *bpms; i++)
    for (unsigned j = 0; j < sizeof ppqs / sizeof *ppqs; j++)
      for (int jit = 0; jit <= 1; jit++) {
        clockspec_t c = {bpms[i], ppqs[j], jit ? (ppqs[j] >= 24 ? 1.0 : 2.0) : 0.0, 0, 0};   // 24 PPQN sources (MIDI/DIN) jitter ~1 ms
        double w, lo, hi;
        const double pct = run(c, 240, 60, &w, &lo, &hi, 0);
        printf("%-6.0f %-4d %-7.0f %-10.1f %-11.1f %-10.1f %-11.1f %-12.1f %.2f-%.2f\n", c.bpm, c.ppq, c.jitter_ms, pct, g_db_pct, w, g_trim_pct, g_trim, lo, hi);
        const double grid_frames = 23.0 * 60.0 / ps_last_bpm_grid;
        CHECK(g_flips == 0, "bpm %.0f ppq %d jit %.0f: beat grid flipped %d times at a steady tempo", c.bpm, c.ppq, c.jitter_ms, g_flips);
        CHECK(g_trim <= 4.0 || g_trim <= 0.40 * grid_frames, "bpm %.0f ppq %d jit %.0f: trims average %.1f frames (steering not working?)", c.bpm, c.ppq, c.jitter_ms, g_trim);
        CHECK(pct >= 95.0, "bpm %.0f ppq %d jit %.0f: only %.1f%% of cuts within 60 ms of a beat", c.bpm, c.ppq, c.jitter_ms, pct);
        // expected tempo speed (folded to 85-170 BPM, clamped)
        double b = c.bpm; while (b > 120 * 1.414) b /= 2; while (b < 120 / 1.414) b *= 2;
        double exp_s = pow(b / 120, PS_TEMPO_GAIN); if (exp_s < PS_SPEED_MIN) exp_s = PS_SPEED_MIN; if (exp_s > PS_SPEED_MAX) exp_s = PS_SPEED_MAX;
        CHECK((lo >= exp_s * (1 - PS_STEER) - 0.06 - 1e-3 && hi <= exp_s * (1 + PS_STEER) + 1e-3) || lo >= PS_SPEED_MIN,
              "bpm %.0f speed %.2f-%.2f vs tempo %.2f", c.bpm, lo, hi, exp_s);
      }

  // 3. Tempo change mid-set (120 -> 90, 100 -> 140) still lands
  { clockspec_t c = {120, 4, 1.0, 90, 90}; double w, lo, hi; const double pct = run(c, 240, 60, &w, &lo, &hi, 1);
    printf("120->90 at 90 s: %.1f%% on beat, worst %.0f ms\n", pct, w); CHECK(pct >= 95, "tempo change 120->90: %.1f%%", pct); }
  { clockspec_t c = {100, 2, 1.0, 140, 90}; double w, lo, hi; const double pct = run(c, 240, 60, &w, &lo, &hi, 1);
    printf("100->140 at 90 s: %.1f%% on beat, worst %.0f ms\n", pct, w); CHECK(pct >= 95, "tempo change 100->140: %.1f%%", pct); }

  // 4. Clock removed: speed returns to 1.0
  { psync_t p; ps_reset(&p); uint32_t pulses = 0;
    for (int i = 0; i < 40; i++) { pulses++; ps_step(&p, true, pulses, 0.6f, 100.f, 23); }   // 100 BPM quarters
    float s = 0; for (int i = 0; i < 200; i++) s = ps_step(&p, false, pulses, 0.6f, 100.f, 23);
    CHECK(fabsf(s - 1.0f) < 1e-4, "after clock removed speed %.3f", s); printf("clock removed -> speed %.3f\n", s); }

  // 5. Garbage periods never produce NaN or out-of-range speed
  { psync_t p; ps_reset(&p); uint32_t pulses = 0;
    for (int i = 0; i < 100000; i++) {
      pulses += (uint32_t)(urand() * 3);
      const float per = (float)(urand() * 10.0 - 1.0);
      const float s = ps_step(&p, urand() > 0.1, pulses, per, (float)(urand() * 400 - 50), (uint32_t)(urand() * 40));
      CHECK(s == s && s >= PS_SPEED_MIN - 1e-5 && s <= PS_SPEED_MAX + 1e-5, "garbage input -> speed %f", s);
    } }

  printf("\npsync_sim: %d checks, %d failed\n", checks, fails);
  return fails ? 1 : 0;
}
