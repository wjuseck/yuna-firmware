// Yuna voice — C interface for main.c / the SAI callback.
#pragma once
#include <stdint.h>
#include <stdbool.h>
typedef struct {
  const char* voice_name; const char* chord_name; const char* vowel_name;
  float pitch_hz, level, cpu_pct;
  float sing_level;   // singing voice only (no spoken lines) - drives the sleep ladder
  bool gate_live, clk_present, knob_moved;
  uint32_t clk_pulses;
  uint32_t onsets;   // note onsets heard (gate, or clock with no gate patched), for the scope flash
  uint32_t gate_rises;   // rising edges on GATE while it is patched (the PERF gate accent)
  float clk_period_s;   // time between the last two clock pulses, s (0 = none yet)
} voice_status_t;
void voice_init(float sample_rate);
void voice_process(int32_t* out, int frames);               // from the SAI DMA interrupt
void voice_set_controls(const float k[5], uint8_t jacks);   // HARM PITCH VOICE VOWEL VOCT (0..1), jack mask
void voice_set_glide(float ms);   // pitch glide time constant, ms (floored at 2)
float voice_get_glide(void);
void voice_set_vibrato(float cents);   // vibrato depth, cents (0 = off, default 12)
float voice_get_vibrato(void);
void voice_set_mode(bool sing);
void voice_get_status(voice_status_t* s);
// reel soundtrack (master clock for the face video)
bool voice_knob_event(void);
bool voice_toggle_lpg(void);
bool voice_toggle_blend(void);   // VOICE positional blend on/off (serial 'm')
void voice_force_voice(float pos);   // test: override VOICE position (slots), -1 = knob
float voice_cpu_peak(bool reset);   // peak audio-callback load %                               // low-pass gate on/off (serial 'a')
void voice_glitch_metric(float* fast, float* slow, uint32_t* onsets);   // singing-voice energy for the face glitch
uint32_t reel_space(void);
void reel_push(const int16_t* a, int n);
uint32_t reel_played(void);
uint32_t reel_underruns(void);
void reel_reset(void);
void reel_run(bool on);
void reel_set_audible(bool on);
