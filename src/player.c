// The face player: plays frames of a clip from the card onto the LCD. Clips with sound play in sync with it (the
// soundtrack is the clock); clips without sound run on a rate-controlled clock so the PERF dance can follow CLOCK.
#include "app.h"

// ── face reel ──
// Four frame buffers: two in AXI SRAM, two in D2 SRAM (the CPU fills them by polled SD reads, the SPI's DMA1
// reads them — no SDMMC IDMA involved, so D2 is fine here). With REEL.BIN the soundtrack is the clock: frame k
// is due once the audio callback has played k x 1,600 samples, so picture and sound cannot drift; if the LCD
// cannot keep up, late frames are dropped and the sound never stutters. SIZZLE.BIN (no audio) runs on the tick.
uint8_t fbuf_axi[2][115200] __attribute__((aligned(32)));
static uint8_t fbuf_d2[2][115200]  __attribute__((aligned(32), section(".sram_d2")));
uint8_t* const vb[NVB] = {fbuf_axi[0], fbuf_axi[1], fbuf_d2[0], fbuf_d2[1]};
static int32_t vq[NVB];                 // frame number held (-1 = free)
static int     v_dma = -1;              // buffer currently on the SPI DMA
bool    video_on = false;
uint32_t v_catchup = 0;
uint32_t v_read = 0, v_shown = 0, v_fps = 0, v_shown_last = 0, v_t_fps = 0, v_t0 = 0, v_drops = 0;
static int16_t v_aud[FACE_AUDIO_SAMPLES];
static bool    ov_done[NVB];   // overlay already drawn on this buffer (never darken a frame twice)

int      cur_clip = -1;
static uint32_t v_base = 0;
bool     singing = false;
uint32_t sing_off_t = 0;

// ── player ── plays frames [lo, lo+len) of a clip. loop < 0: once, then p_done(); loop >= 0: forever,
// wrapping back to frame loop (IDLE loops from 0; DROWSY/SLEEP from 7, after their glitch-in). Frame numbers in
// vq / v_read / clip_clock() are logical (0 = the first frame played); phys() maps them to the clip's own frames.
int32_t p_lo = 0, p_len = 0, p_loop = -1;
uint32_t phys(uint32_t L) {
  if (p_loop < 0 || L < (uint32_t)p_len) return (uint32_t)p_lo + L;
  return (uint32_t)(p_lo + p_loop) + (L - (uint32_t)p_loop) % (uint32_t)(p_len - p_loop);
}
// clips without sound run on a rate-controlled clock so the PERF dance can follow CLOCK. Position is kept
// in 1/65536 frames; a rate change folds the time so far into the position first, so speed changes never jump.
static uint64_t v_pos_q = 0;            // frames x 65536 played up to v_rate_t
static uint32_t v_rate_t = 0, v_rate_q = 0;   // tick of the last fold; frames x 65536 per ms
float    v_speed = 1.0f;
static uint64_t pos_q_now(void) { return v_pos_q + (uint64_t)(HAL_GetTick() - v_rate_t) * v_rate_q; }
void clock_set_speed(float sp) {
  if (cur_clip < 0) return;
  const uint32_t now = HAL_GetTick();
  v_pos_q += (uint64_t)(now - v_rate_t) * v_rate_q; v_rate_t = now;
  v_speed = sp;
  v_rate_q = (uint32_t)((float)face.clip[cur_clip].fps * 65.536f * sp + 0.5f);
}
static uint32_t clip_clock(void) {       // the logical frame that should be on screen now
  const clip_t* cp = &face.clip[cur_clip];
  if (cp->has_audio) return v_base + reel_played() / FACE_AUDIO_SAMPLES;   // the soundtrack is the clock
  return v_base + (uint32_t)(pos_q_now() >> 16);
}
float clip_pos_f(void) {          // fractional frame position (clips without sound)
  return (float)v_base + (float)pos_q_now() * (1.0f / 65536.0f);
}
static bool read_one(void) {             // read the next record into a free buffer; false if nothing to do
  const clip_t* cp = &face.clip[cur_clip];
  int b = -1;
  for (int i = 0; i < NVB; i++) if (vq[i] < 0 && i != v_dma) { b = i; break; }
  if (p_loop < 0 && v_read >= (uint32_t)p_len) return false;         // one-shot: nothing past the end
  if (cp->has_audio && reel_space() > 16384u - 3u * FACE_AUDIO_SAMPLES) {   // < 3 frames of sound left:
    if (b < 0 || reel_space() > 16384u - FACE_AUDIO_SAMPLES) {               // sound first, skip this picture
      if (!face_read_audio(cur_clip, phys(v_read), v_aud)) memset(v_aud, 0, sizeof v_aud);
      reel_push(v_aud, FACE_AUDIO_SAMPLES); v_read++; v_catchup++;
      return true;
    }
  }
  if (b < 0) return false;
  if (cp->has_audio ? reel_space() < FACE_AUDIO_SAMPLES : v_read > clip_clock() + NVB) return false;
  bool ok = face_read_frame(cur_clip, phys(v_read), vb[b], v_aud);
  if (cp->has_audio) {                   // the soundtrack must keep flowing even if a frame failed to read
    if (!ok) memset(v_aud, 0, sizeof v_aud);
    reel_push(v_aud, FACE_AUDIO_SAMPLES);
  }
  if (ok) { vq[b] = (int32_t)v_read; ov_done[b] = false; }
  v_read++;
  return true;
}
bool play(int c, uint32_t lo, uint32_t len, int32_t loop) {
  if (c < 0 || !face.clip[c].ok || !len || lo + len > face.clip[c].frames) return false;
  if (cur_clip >= 0 && face.clip[cur_clip].has_audio) reel_run(false);
  for (int i = 0; i < NVB; i++) vq[i] = -1;               // the buffer on the DMA (v_dma) finishes on its own
  cur_clip = c; p_lo = (int32_t)lo; p_len = (int32_t)len; p_loop = loop < (int32_t)len ? loop : 0;
  v_t0 = HAL_GetTick(); v_base = 0; v_read = 0;
  v_pos_q = 0; v_rate_t = v_t0; v_speed = 1.0f; v_rate_q = (uint32_t)(face.clip[c].fps * 65536u / 1000u);
  if (face.clip[c].has_audio) {
    reel_reset();
    for (int i = 0; i < 3; i++) read_one();               // pre-roll: 100 ms of picture and sound
    reel_run(true);
  }
  return true;
}
bool play_clip(int c, int32_t loop) { return c >= 0 && play(c, 0, face.clip[c].frames, loop); }
bool p_done(void) { return cur_clip < 0 || (p_loop < 0 && clip_clock() >= (uint32_t)p_len); }

// glitch amount from her singing voice. A steady drone reads calm (fast ~ slow); changes and note onsets read
// as energy, with a spike on each new gate/clock note that decays over a few frames. Her spoken lines don't count.
bool  glitch_on = false;   // off by default (too busy on screen); serial g toggles
float gl_spike = 0.f, gl_amt = 0.f;
static uint32_t gl_last_on = 0;
static float glitch_amount(void) {
  float f, sl; uint32_t on; voice_glitch_metric(&f, &sl, &on);
  float audible = f / 0.05f; if (audible > 1.f) audible = 1.f;
  float energy = f / (sl + 1e-4f) - 1.0f; if (energy < 0.f) energy = 0.f; if (energy > 1.5f) energy = 1.5f;
  gl_spike *= 0.55f;
  if (on != gl_last_on) { gl_last_on = on; gl_spike = 0.55f * audible; }
  float a = 0.30f * energy * audible + gl_spike;
  if (!glitch_on || !st.chatperf || shushed) a = 0.f;           // PERF singing only
  return a > 0.85f ? 0.85f : a;
}
void video_step(void) {
  if (!video_on || !face.ok) return;
  director();
  if (cur_clip < 0) return;
  if (!lcd_dma_busy()) {                 // show first: the LCD is the bottleneck, never let it wait on a read
    v_dma = -1;
    const int32_t c = (int32_t)clip_clock();
    int best = -1;
    for (int i = 0; i < NVB; i++) if (vq[i] >= 0 && vq[i] <= c && (best < 0 || vq[i] > vq[best])) best = i;
    if (best >= 0) {
      for (int i = 0; i < NVB; i++) if (i != best && vq[i] >= 0 && vq[i] < vq[best]) { vq[i] = -1; v_drops++; }
      gl_amt = glitch_amount();
      if (gl_amt > 0.02f && !ov_done[best]) { face_glitch(vb[best], gl_amt); SCB_CleanDCache_by_Addr((uint32_t*)vb[best], 115200); }
      if (accent_live && !ov_done[best]) {   // gate accent, fading over ACCENT_MS
        const uint32_t age = HAL_GetTick() - accent_t;
        if (age >= ACCENT_MS || state != S_GROOVE) accent_live = false;
        else { face_accent(vb[best], 1.0f - (float)age / (float)ACCENT_MS); SCB_CleanDCache_by_Addr((uint32_t*)vb[best], 115200); }
      }
      if ((scr_mode == SCR_SUBS || note_on || rack_power_missing()) && !ov_done[best] && overlay_draw(vb[best], HAL_GetTick())) SCB_CleanDCache_by_Addr((uint32_t*)vb[best], 115200);
      ov_done[best] = true;
      if (lcd_frame_dma(vb[best])) { v_dma = best; vq[best] = -1; v_shown++; }
    }
  }
  read_one();
  uint32_t now = HAL_GetTick();
  if (now - v_t_fps >= 1000) { v_fps = v_shown - v_shown_last; v_shown_last = v_shown; v_t_fps = now; }
}
void video_start(void) {
  if (!face.ok) return;
  while (lcd_dma_busy()) {}
  v_dma = -1; v_drops = 0; cur_clip = -1;
  { const uint32_t* uid = (const uint32_t*)UID_BASE; rng_s ^= uid[0] ^ uid[1] ^ uid[2] ^ (HAL_GetTick() * 2654435761u) ^ st.adc[0] ^ (st.adc[1] << 12); if (!rng_s) rng_s = 1; }
  video_on = true;
  director_reset();
}
void video_stop(void) { if (floor_mine || beat_pending) floor_release(); beat_pending = false; floor_wait_t = 0; video_on = false; reel_run(false); cur_clip = -1; while (lcd_dma_busy()) {} lcd_dirty_mode = true; }
