// app.h: what Yuna's application files share with each other.
//
// The application is split by job:
//   main.c      power-on sequence, the main loop, reboot into update mode, fault handlers
//   controls.c  knobs and CV -> the voice; the SHH button, glide and vibrato editing; CHAT/PERF -> what she sings
//   player.c    plays face clips from the card onto the screen, with their sound, at a controllable speed
//   director.c  decides what her face does: idle, spoken lines, glances, startles, the sleep ladder, the PERF dance
//   lines.c     the 500 spoken lines (LINE1-3.BIN) and extra line packs (*.YPK)
//   screen.c    screen modes: subtitles, knob labels, the settings display, the scope, notices, the power-on menu
//   card.c      the microSD card: mounting, hot-plug, firmware updates from the card, USB drive mode
//   console.c   the USB serial console: status lines, the start-up report, developer keys
// Everything else (voice.cpp, face.c, periph.c, lcd.c, update.c, bus.c, ...) has its own header.
#pragma once
#include "board.h"
#include "lcd.h"
#include "tests.h"
#include "voice.h"
#include "face.h"
#include "ytext.h"
#include "tusb.h"
#include "update.h"
#include "bus.h"
#include "msc.h"
#include "ypack.h"
#include "ykey.h"
#include "psync.h"
#include "lines.h"
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <math.h>

// ── outside the application: clock.c, settings.c ──
extern bool g_clock_on_hsi;
void clock_init(void);
void settings_load(void);
uint8_t settings_screen(void);                // saved screen mode
bool settings_save_screen(uint8_t m);
bool settings_fault_recover(void);
bool settings_drive_off(void);                // USB drive mode switched off (serial 'u')
bool settings_save_drive_off(bool off);

// Jack-detect bits in st.jacks (bit n = jack n+1 has a cable in it)
#define JACK_CHORD_CV    (1u << 0)
#define JACK_PITCH_CV    (1u << 1)   // knob and CV are summed in hardware, so no glide edit while patched
#define JACK_VOICE_CV    (1u << 2)   // ... and no vibrato edit
#define JACK_VOWEL_CV    (1u << 3)
#define JACK_GATE        (1u << 5)
#define JACK_VOCT        (1u << 6)
#define JACK_OUT         (1u << 7)

// ── main.c ──
void reboot_to_dfu(void);                     // into the ST bootloader (USB-C update mode)
extern char g_ver[16];                        // "1.0.0"

// ── controls.c ──
extern bool shushed;                          // SHH latch (comes up off)
extern bool shh_last;
extern bool boot_hold;                        // SHH was held at power-on: the button is ignored until it is released
extern bool glide_mode;                       // SHH held 2 s: PITCH sets glide, VOICE sets vibrato
extern float glide_x, vib_x;                  // their settings, 0..1 on the knob scale
extern int edit_last;                         // 0 = glide, 1 = vibrato: what the light and the screen show
extern bool pitch_hold;
extern float g_knob[5];                       // knob + CV readings 0..1 (CHORD, PITCH, VOICE, VOWEL, V/OCT)
extern bool lcd_dirty_mode;
float glide_ms_from_x(float x);
float vib_cents_from_x(float x);
void controls_poll(void);
void usb_poll(void);                          // USB + knobs; also called from inside long screen transfers
void panel_logic(void);
bool rack_power_missing(void);                // USB power only: the analog section is off

// ── player.c ──
#define NVB 4                                 // frame buffers
#define FRAME_BYTES 115200                    // 240 x 240 RGB565
extern uint8_t fbuf_axi[2][FRAME_BYTES];
extern uint8_t* const vb[NVB];
extern bool video_on;
extern int cur_clip;
extern int32_t p_len, p_loop;
extern float v_speed;
extern uint32_t v_read, v_fps, v_drops, v_catchup;
extern bool singing;
extern uint32_t sing_off_t;
extern bool glitch_on;
extern float gl_amt;
uint32_t phys(uint32_t logical_frame);
void clock_set_speed(float speed);
float clip_pos_f(void);
bool play(int clip, uint32_t lo, uint32_t len, int32_t loop);
bool play_clip(int clip, int32_t loop);
bool p_done(void);
void video_step(void);
void video_start(void);
void video_stop(void);

// ── director.c ──
enum { S_BOOT, S_IDLE, S_BEAT, S_GLANCE, S_YAWN, S_DROWSY, S_SLEEP, S_WAKE, S_GROOVE, S_STARTLE };
extern const char* const kState[10];
extern int state;
extern uint32_t rng_s;
extern uint32_t beat_at, ladder_skew;
extern bool beat_now;
extern uint32_t jolt_t, touch_t;
extern bool jolt_pending;
extern uint16_t a_peak;                       // biggest jolt in the last second (mg)
extern psync_t ps;                            // PERF clock sync
extern bool ps_on;
extern uint32_t ps_n_cut;
extern bool accent_on, accent_live;
extern uint32_t accent_t;
#define ACCENT_MS 260u                        // the gate flash in PERF fades over this long
extern bool beat_pending, floor_mine;
extern uint32_t floor_wait_t, n_floor_waits, n_floor_skips, n_floor_lost;
#define STARTLE_MG 2000                       // a knock: the acceleration jumps this far (mg) from its slow average
uint32_t rnd(void);
uint32_t idle_ms(void);
void floor_release(void);
void director_reset(void);
void director(void);

// ── lines.c: lines.h ──

// ── screen.c ──
enum { SCR_YUNA = 0, SCR_SUBS, SCR_DISPLAY, SCR_SCOPE, SCR_OFF, SCR_N };
extern const char* const kScrName[SCR_N];
extern const char* const kScrKey[SCR_N];
extern uint8_t scr_mode;
extern bool card_checked;                     // the card has been looked at once
extern bool dbg_page, face_off_dbg, disp_dirty;
extern int n_subs, sub_line;
extern char card_note[40];
extern uint32_t note_t0;
extern bool note_on;
#define NOTE_MS 15000u
void values_update(uint32_t now);
void display_step(uint32_t now);
void scope_step(uint32_t now);
void label_track(uint32_t now);
void load_subs(void);
void sub_start(int line);
bool overlay_draw(uint8_t* fb, uint32_t now);
void splash_show(uint8_t mode, bool holding);
void screen_apply(void);
void draw(void);                              // the status page (no card, or the face switched off)

// ── card.c ──
void card_mount(void);
void update_check(bool dry_run);
void card_step(uint32_t now);
bool usb_step(uint32_t now);                  // true while a computer has the card

// ── console.c ──
void out(const char* fmt, ...);
const char* note_name(float hz, char* buf);
void console_poll(uint32_t now);
void bus_status(uint32_t now);                 // her state for the band (speaking, PERF, asleep, SHH)
