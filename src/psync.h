// PERF sync: makes the dance follow CLOCK.
//   1. Speed follows tempo. The clock rate is folded by octaves onto a quarter-note beat near 120 BPM, so 1, 2, 4 or
// more pulses per beat all work. Playback speed = (beat / 120 BPM)^2 (squared so tempo changes read clearly), held within 0.60x .. 1.50x.
//   2. Cuts land on the beat. On every pulse the remaining frames of the current segment are steered (within +-12 %
//      of the tempo speed) so the segment ends on a beat, a downbeat (every 4 beats) when one is in reach. When no
//      beat is in reach the segment is cut at the last beat before its end (at most one beat is trimmed).
// No clock patched: speed 1.0, nothing changes. Pure logic, no hardware: host-tested in tests/psync_sim.c.
#pragma once
#include <stdint.h>
#include <stdbool.h>

#define PS_REF_HZ      2.0f     // the clips' own groove is treated as 120 BPM quarter notes
#define PS_SPEED_MIN   0.60f
#define PS_SPEED_MAX   1.50f
#define PS_TEMPO_GAIN  2.0f   // speed = (beat/120)^gain, so 100 vs 140 BPM is 0.69x vs 1.36x
#define PS_STEER       0.12f    // steering may move speed this far (fraction) from the tempo speed
#define PS_STEP_MAX    0.06f    // largest speed change at one pulse (no visible lurch)
#define PS_BEATS_BAR   4u
#define PS_MIN_SHOW    12       // never cut a segment that has shown fewer frames than this

typedef struct {
  bool     locked;              // a clock is present and at least two pulses have been timed
  uint32_t last_pulses;         // voice clk_pulses at the last step
  uint32_t idx;                 // pulses since the lock (downbeat when idx % ppbar == 0)
  int      k;                   // octave fold applied to the base rate (k < 0: one pulse spans 2^-k beats)
  uint32_t ppb;                 // pulses per beat (>= 1): 1, 2, 4 ... or 24, 48 ... for 24 PPQN clocks
  bool     ppq24;               // the clock looks like 24 PPQN (DIN sync / MIDI-rate): pulses faster than 16 Hz
  uint32_t ppbar;               // pulses per bar (>= 1)
  float    period_s;            // smoothed pulse period
  float    p_hist[3];           // last three raw periods (median filter)
  int      n_hist;
  int      big_n;               // pulses in a row that disagree with the tempo by > 20 %
  float    tempo_speed;         // speed from tempo alone
  float    speed;               // speed applied to the dance
  float    target;              // steering target at the last pulse
  bool     retarget;            // a new segment started: steer at the next pulse
  bool     cut;                 // cut the segment now (taken by ps_take_cut)
  float    seg_frames0;         // frames_left when the segment started (-1 = not seen yet)
  uint32_t n_pulses_seen;
  uint32_t n_cuts, n_steer_db, n_steer_beat;
} psync_t;

void  ps_reset(psync_t* p);
// Call every director pass. frames_left: frames still to play in the current dance segment, fractional (< 0: not dancing).
// Returns the speed to apply (1.0 when no clock).
float ps_step(psync_t* p, bool clk_present, uint32_t clk_pulses, float clk_period_s, float frames_left, uint32_t fps);
void  ps_new_segment(psync_t* p);       // a dance segment just started
bool  ps_on_downbeat(const psync_t* p); // the last pulse was a downbeat
bool  ps_take_cut(psync_t* p);          // true once when the segment should be cut on this beat
float ps_bpm(const psync_t* p);         // folded beat tempo (0 when not locked)
