// The director: what her face does, moment to moment. CHAT, SHH and PERF behaviour, spoken lines and the talking floor
// on the band bus, glances, startles, the sleep ladder, and the PERF dance (segment choice, tempo, cuts on the beat).
#include "app.h"

// ── PERF director ── the reel is cut into segments on the card; picks one at random each time the last ends.
// Rules: side and front strictly alternate, so her facing direction (L/R) can only change across a
// front shot; eye-contact/smile fronts (E) about 1 in 4 fronts and never one of the last two used; never the same
// file twice in a row.
uint32_t rng_s = 0x9E3779B9u;
uint32_t rnd(void) { rng_s ^= rng_s << 13; rng_s ^= rng_s >> 17; rng_s ^= rng_s << 5; return rng_s; }
static int g_last_side = -1, g_last_front = -1, g_recent_e[2] = {-1, -1};
static bool g_next_side = true;
static int g_collect(int* pool, const char* kinds, int not1, int not2, int not3) {
  int n = 0;
  for (int c = CLIP_G0; c < CLIP_G0 + face.n_groove; c++)
    if (face.clip[c].ok && strchr(kinds, face.clip[c].kind) && c != not1 && c != not2 && c != not3) pool[n++] = c;
  return n;
}
static int groove_count(void) { int p[MAX_GROOVE]; return g_collect(p, "LRFE", -1, -1, -1); }
static int groove_pick(void) {
  int pool[MAX_GROOVE], n = 0;
  for (int attempt = 0; attempt < 2 && !n; attempt++, g_next_side = !g_next_side) {   // no clips of a kind: use the other
    if (g_next_side) {
      n = g_collect(pool, "LR", g_last_side, -1, -1);
      if (!n) n = g_collect(pool, "LR", -1, -1, -1);
    } else {
      n = (rnd() % 4 == 0) ? g_collect(pool, "E", g_recent_e[0], g_recent_e[1], -1) : 0;
      if (!n) n = g_collect(pool, "F", g_last_front, -1, -1);
      if (!n) n = g_collect(pool, "F", -1, -1, -1);
      if (!n) n = g_collect(pool, "E", g_recent_e[1], -1, -1);
    }
    if (n) break;
  }
  if (!n) return -1;
  const int c = pool[rnd() % n];
  const char k = face.clip[c].kind;
  if (k == 'L' || k == 'R') { g_last_side = c; g_next_side = false; }
  else { g_last_front = c; g_next_side = true; if (k == 'E') { g_recent_e[0] = g_recent_e[1]; g_recent_e[1] = c; } }
  return c;
}

// ── companion director ──
//   power-on: BOOT (lean in), then idle.
//   CHAT: idle; every 31-60 s a beat — a spoken line with its sound, or the NOTICE eye close-up, as likely as any one line (1 in 501); with a clock
//         patched the beat waits for the next clock pulse.
//   SHH:  idle only (no beats); everything below still runs.
//   PERF: dance segments only (the groove director), continuously, singing or not — she grooves to the whole
//         patch even when she can't hear it. The inactivity ladder is paused while she dances.
//   Inactivity ladder (any jack, knob, button, lever or singing resets it): YAWN once at 30 min, DROWSY loop at 35,
//         SLEEP loop at 40. While drowsy or asleep, a jack plug, a knob turn, a button, the lever or her voice -> WAKE.
//   Jack plugged in while idle -> GLANCE (looks down at the patch), at most once a minute.
//   A knock on the case while idle in CHAT -> STARTLE (at most every 30 s); never in PERF.
// Every behaviour clip has a 7-frame glitch in and out of the idle face baked in (build_pack.py), so cuts are clean.
const char* const kState[] = {"boot", "idle", "beat", "glance", "yawn", "drowsy", "asleep", "wake", "groove", "startle"};
#define LOOP_FROM 7                                // DROWSY/SLEEP loop after their glitch-in
#define YAWN_MS   (30u * 60000u)
#define DROWSY_MS (35u * 60000u)
#define SLEEP_MS  (40u * 60000u)
// startle (LIS3DH, 100 Hz): a jolt = the acceleration jumps >= STARTLE_MG away from its slow (~0.5 s) average —
// a tap on the case or a knock on the rail. Tilting or carrying the case is too slow to count. A jolt within 2 s
// before (or 0.3 s after) a jack, knob, button or lever change is patching, not a surprise, and is ignored.
// CHAT, or SHH in either mode — a live PERF set is never interrupted. Plays from idle; while drowsy or asleep a jolt wakes her instead.
#define STARTLE_QUIET_MS   2000u
#define STARTLE_CONFIRM_MS 300u
#define STARTLE_COOL_MS    30000u
#define GLANCE_COOL_MS 60000u   // one glance per minute however many cables go in
int state = S_BOOT;
uint32_t last_act = 0, ladder_skew = 0, beat_at = 0, d_clk = 0;
static uint8_t d_jacks = 0;
bool d_perf = false, d_shh = false, yawn_done = false, beat_now = false;
static uint32_t n_beats = 0, glance_t = 0;
uint32_t touch_t = 0, jolt_t = 0, startle_t = 0, a_t = 0;
bool jolt_pending = false, startled = false, a_init = false;
static float a_lp[3];
uint16_t a_peak = 0;
static void acc_step(uint32_t now) {      // 100 Hz: track the slow average, flag a jolt
  if (st.acc != T_OK || now - a_t < 10) return;
  a_t = now;
  acc_poll();
  const float a[3] = {(float)st.ax, (float)st.ay, (float)st.az};
  if (!a_init) { for (int i = 0; i < 3; i++) a_lp[i] = a[i]; a_init = true; return; }
  float d2 = 0.f;
  for (int i = 0; i < 3; i++) { const float e = a[i] - a_lp[i]; d2 += e * e; a_lp[i] += e * 0.02f; }
  const uint16_t d = (uint16_t)sqrtf(d2);
  if (d > a_peak) a_peak = d;
  if (d >= STARTLE_MG && !jolt_pending) { jolt_pending = true; jolt_t = now; }
}
static bool glanced = false;

uint32_t idle_ms(void) { return HAL_GetTick() - last_act + ladder_skew; }
// "hello" beat: after PERF -> CHAT, SHH released in CHAT, or a cable into OUT in CHAT, her next beat is a
// spoken line exactly 1 s later (not the 31-60 s wait, never the eye look). Also after power-on in CHAT. It waits for nothing else but an ongoing clip.
#define HELLO_MS    1000u   // 1 s, fixed so demos are predictable
static bool quick_beat = false;
static void schedule_beat(void) {
  beat_at = HAL_GetTick() + (quick_beat ? HELLO_MS : 30000u + (1u + rnd() % 30u) * 1000u);
}
// PERF sync (psync.c): with CLOCK patched the dance speed follows the tempo (0.80-1.25x) and each segment is
// steered to end on a beat (a downbeat when one is in reach), where the next segment starts. No clock: as before.
psync_t ps;
bool ps_on = true;                 // serial t toggles
uint32_t ps_n_cut = 0;
static bool start_groove(void) {
  if (groove_count()) { const int c = groove_pick(); if (c >= 0 && play_clip(c, -1)) {
      state = S_GROOVE; ps_new_segment(&ps);
      if (ps_on && v_speed != ps.speed && !face.clip[c].has_audio) clock_set_speed(ps.speed);   // keep the current tempo speed
      return true; } }
  if (play_clip(CLIP_SING, 0)) { state = S_GROOVE; ps_new_segment(&ps); return true; }   // no segments on the card: SING.BIN, one long dance
  return false;
}
// gate accent: each new gate while she dances = a magenta pulse (side glow + light wash) (face.c face_accent).
bool accent_on = true;             // serial j toggles
uint32_t accent_t = 0, d_gate = 0;
bool accent_live = false;
// the talking floor (ybus.h): before a spoken line she asks the bus for the floor; a band mate already talking
// makes her wait (up to FLOOR_WAIT_MS, then the beat is skipped). Alone on the bus the floor is granted at once.
#define FLOOR_WAIT_MS 15000u
bool beat_pending = false, floor_mine = false;
uint32_t floor_wait_t = 0, n_floor_waits = 0, n_floor_skips = 0, n_floor_lost = 0;
void floor_release(void) { ybus_t* b = bus_get(); if (b) ybus_floor_release(b, HAL_GetTick()); floor_mine = false; }
static void go_base(void) {               // where she rests: grooving in PERF (not shushed), else idle
  if (floor_mine || beat_pending) floor_release();
  beat_pending = false; floor_wait_t = 0;
  cur_line = -1;
  if (st.chatperf && !shushed && start_groove()) return;
  state = S_IDLE;
  if (!play_clip(CLIP_IDLE, 0) && !play_clip(CLIP_REEL, 0)) play_clip(CLIP_SING, 0);
  schedule_beat();
}
static void beat(void) {
  const bool hello = quick_beat; quick_beat = false;
  schedule_beat(); n_beats++;
  if (!hello) {   // a pack line (hello beats stay predictable)
    const int i = pack_line_pick();
    const line_t* l = line_at(i);
    if (l && play(l->clip, l->start, l->n, -1)) { state = S_BEAT; cur_line = i; sub_start(i); return; }
  }
  const bool want_line = n_lines && (hello || rnd() % (uint32_t)(n_lines + 1) != 0 || !face.clip[CLIP_NOTICE].ok);   // the look = one more "line"
  if (want_line) {
    const int i = line_pick();
    if (i >= 0 && play(lines[i].clip, lines[i].start, lines[i].n, -1)) { state = S_BEAT; cur_line = i; sub_start(i); return; }
  }
  if (play_clip(CLIP_NOTICE, -1)) state = S_BEAT;
}
void director_reset(void) {
  ps_reset(&ps); accent_live = false;
  d_jacks = st.jacks; d_perf = st.chatperf; d_shh = shushed;   // cables already patched at power-on are not "plugs"
  touch_t = HAL_GetTick(); jolt_pending = false;
  last_act = HAL_GetTick(); ladder_skew = 0; yawn_done = false; cur_line = -1;
  quick_beat = !st.chatperf && !shushed;                     // powered on in CHAT: first line 3 s after the boot clip
  if (play_clip(CLIP_BOOT, -1)) state = S_BOOT; else go_base();
}
void director(void) {
  voice_status_t v; voice_get_status(&v);
  const uint32_t now = HAL_GetTick();
  const float lvl = v.sing_level * 1200.f;   // was v.level, which included her own spoken lines - every CHAT line reset the ladder, so she never slept     // thresholds: >= 40 on / <= 20 off (0-254 scale), 300 ms hold
  if (lvl >= 40.f) { singing = true; sing_off_t = now; }
  else if (lvl > 20.f) sing_off_t = now;
  else if (singing && now - sing_off_t > 300) singing = false;

  bool plug = false, nudge = false;
  const uint8_t j = st.jacks;
  const uint8_t d_jacks_prev_out = d_jacks;          // jack state before this pass (for the OUT plug edge)
  if (j & ~d_jacks) plug = nudge = true;                  // a cable went in
  if (j != d_jacks) nudge = true;                         // ...or came out
  d_jacks = j;
  if (voice_knob_event()) nudge = true;
  if (st.chatperf != d_perf || shushed != d_shh) {
    if (!st.chatperf && !shushed && (d_perf || d_shh)) { quick_beat = true; schedule_beat(); }   // into CHAT, or SHH released in CHAT
    nudge = true; d_perf = st.chatperf; d_shh = shushed;
  }
  const bool out_plug = ((j & ~d_jacks_prev_out) & JACK_OUT) && !st.chatperf && !shushed;
  if (out_plug) { quick_beat = true; schedule_beat(); }   // cable into OUT: she says hello instead of glancing
  const bool clk_tick = v.clk_pulses != d_clk; d_clk = v.clk_pulses;
  if (nudge) touch_t = now;
  const bool knock_ok = !st.chatperf || shushed;   // CHAT, or SHH in either mode (shushed she is idle, not dancing) - never a live PERF set
  if (knock_ok && (state == S_IDLE || state == S_DROWSY || state == S_SLEEP)) acc_step(now);   // only where a knock does something (never during a line)
  bool jolt = false;
  if (jolt_pending && now - jolt_t >= STARTLE_CONFIRM_MS) {
    jolt_pending = false;
    jolt = (int32_t)(jolt_t - touch_t) > (int32_t)STARTLE_QUIET_MS;   // no touch from 2 s before to 0.3 s after
    if (jolt) nudge = true;                                           // a knock is still "someone is here"
  }
  if (nudge || singing) { last_act = now; ladder_skew = 0; yawn_done = false; }
  const bool perf_on = st.chatperf && !shushed;   // PERF = dance clips only, whether or not she is singing
  if (v.gate_rises != d_gate) {   // a new gate while she dances -> accent
    d_gate = v.gate_rises;
    if (accent_on && perf_on && state == S_GROOVE && (st.jacks & JACK_GATE)) { accent_t = now; accent_live = true; }
  }
  if (perf_on) { last_act = now; ladder_skew = 0; yawn_done = false; }   // no yawning or dozing mid-set

  switch (state) {
    case S_BOOT: case S_GLANCE: case S_YAWN: case S_WAKE: case S_STARTLE:
      if (p_done()) go_base();
      break;
    case S_BEAT:                          // SHH or PERF cuts a beat short; otherwise it plays out (glitch-out baked in)
      if (bus_get() && ybus_floor_lost(bus_get())) { n_floor_lost++; go_base(); break; }   // a band mate had it
      if (shushed || st.chatperf || p_done()) go_base();
      break;
    case S_DROWSY: case S_SLEEP:
      if (nudge || singing) { if (play_clip(CLIP_WAKE, -1)) state = S_WAKE; else go_base(); break; }
      if (state == S_DROWSY && idle_ms() >= SLEEP_MS && play_clip(CLIP_SLEEP, LOOP_FROM)) state = S_SLEEP;
      break;
    case S_GROOVE:   // PERF is dance-only — she grooves to the whole patch, heard or not
      if (!perf_on) { go_base(); break; }                                  // SHH / CHAT: right away
      if (cur_clip >= 0 && !face.clip[cur_clip].has_audio) {   // follow CLOCK
        const float left = (p_loop < 0 && cur_clip != CLIP_SING) ? (float)p_len - clip_pos_f() : -1.0f;
        const float sp = ps_step(&ps, ps_on && v.clk_present, v.clk_pulses, v.clk_period_s, left, face.clip[cur_clip].fps);
        if (fabsf(sp - v_speed) > 0.002f) clock_set_speed(sp);
        if (ps_take_cut(&ps)) { ps_n_cut++; start_groove(); break; }       // cut on this beat
      }
      if (p_done()) start_groove();
      break;
    default:                              // S_IDLE
      if (perf_on && start_groove()) break;
      if (jolt && knock_ok && (!startled || now - startle_t >= STARTLE_COOL_MS) && play_clip(CLIP_STARTLE, -1)) {
        state = S_STARTLE; startled = true; startle_t = now; break;
      }
      if (plug && !out_plug && (!glanced || now - glance_t >= GLANCE_COOL_MS) && play_clip(CLIP_GLANCE, -1)) {
        state = S_GLANCE; glanced = true; glance_t = now; break;
      }
      { const uint32_t im = idle_ms();
        if (im >= SLEEP_MS && play_clip(CLIP_SLEEP, LOOP_FROM)) { state = S_SLEEP; break; }
        if (im >= DROWSY_MS && play_clip(CLIP_DROWSY, LOOP_FROM)) { state = S_DROWSY; break; }
        if (im >= YAWN_MS && !yawn_done) { yawn_done = true; if (play_clip(CLIP_YAWN, -1)) { state = S_YAWN; break; } }
        if (!st.chatperf && !shushed && im < YAWN_MS &&
            (beat_now || ((int32_t)(now - beat_at) >= 0 && (quick_beat || !v.clk_present || clk_tick)))) { beat_now = false; beat_pending = true; }   // a hello doesn't wait for the clock
        if (beat_pending && (st.chatperf || shushed || im >= YAWN_MS)) { beat_pending = false; floor_wait_t = 0; floor_release(); }
        if (beat_pending) {   // speak only with the floor
          ybus_t* b = bus_get();
          const ybus_floor_t f = b ? ybus_floor_request(b, now) : YFL_MINE;
          if (f == YFL_MINE) {
            beat_pending = false; floor_wait_t = 0;
            beat();
            if (state == S_BEAT && cur_line >= 0) floor_mine = true;   // held until the line ends (go_base)
            else floor_release();                                // the silent eye look, or nothing played: give it back
          } else {
            if (!floor_wait_t) { floor_wait_t = now | 1u; n_floor_waits++; }
            else if (now - floor_wait_t > FLOOR_WAIT_MS) { beat_pending = false; floor_wait_t = 0; floor_release(); schedule_beat(); n_floor_skips++; }
          }
        }
      }
      break;
  }
}
