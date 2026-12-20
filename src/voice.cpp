// ============================================================================
//  YUNA VOICE — the sung voice, STM32H743 (rev 4.x).
//  Signal path, per sample:
//    glottal source (Rosenberg) or saw/square oscillators -> vocal tract (Klatt cascade or parallel SVF formants)
//    -> harmonizer (Plaits chord set) -> articulation (low-pass gate on GATE) -> mute (CHAT/SHH) -> the card's
//    spoken-line audio mixed in -> output trim and soft limiter.
//  Controls: knobs and V/OCT arrive from the ADC via voice_set_controls(); GATE/CLK are read from GPIO
//  (PD0/PD1 via the CD40106); the jack mask comes from the board's 8 jack-detect lines.
//  Uses DaisySP (Electrosmith, MIT) for oscillators, SVFs and noise; the resonators and glottal source are our own.
//  Output: SAI1 -> PCM5102A, 32-bit I2S, 48 kHz. Called from the SAI DMA half/complete interrupt.
// ============================================================================
#include "daisysp.h"
#include <math.h>
#include <stdint.h>
extern "C" {
#include "board.h"
#include "voice.h"
}
using namespace daisysp;

static inline uint32_t NowMs() { return HAL_GetTick(); }

// ---- Milestone B / gate tunables ----
static const float kEnvAtk      = 0.010f;   // output envelope follower attack  (~2 ms)
static const float kEnvRel      = 0.0005f;  // ... release (~40 ms)
static const float kAmpScale    = 1200.0f;  // envelope -> byte; voice peaks ~0.2 -> ~150-200
static const float kGateAtkMs   = 10.0f;
static const float kGateRelMs   = 200.0f;
static const float kGateHoldS   = 4.0f;     // no gate edge for this long -> free drone
static volatile float outEnv    = 0.0f;     // read by the main loop
static volatile float singEnv   = 0.0f;   // her SINGING voice only (after the CHAT/SHH mute, before the spoken lines)
static float          gateEnv   = 1.0f;     // 1 = free drone
static float          gateAtkCoef=0.002f, gateRelCoef=0.0001f;
static uint32_t       sinceEdge = 0xFFFFFFFFu;   // samples since last rising edge
static bool           lastGate  = false;
static volatile bool  gateLive  = false;    // true while the gate is steering the voice
// ---- ARTICULATION: a low-pass gate. Only with GATE patched; no cable = the
//      free drone exactly as before. Each rising gate opens level AND brightness together (vactrol-like), the note sags
//      slowly while the gate is held and falls away after it closes, so the GATE LENGTH sets the decay: short gates pluck,
//      long gates swell and sustain. Each voice adds its own flavour (plucky voices shorter, pads longer).
static volatile bool  lpgOn     = true;   // serial 'a' toggles (A/B against the on/off gate)
static float          lpgEnv    = 0.0f;     // 0..1 "vactrol" state
static float          lpgLp1 = 0.f, lpgLp2 = 0.f;   // 2-pole brightness filter state
static float          lpgAtkCoef = 0.01f, lpgHoldCoef = 0.0001f, lpgRelCoef = 0.001f;
static inline float fastPow2(float x){ int i=(int)x; if(x<0.f) i--; float f=x-(float)i; float p=1.0f+f*(0.6931472f+f*(0.2402265f+f*0.0555041f)); union{float f; int32_t i;} u; u.f=p; u.i+=i<<23; return u.f; }
//                                      01   02   03   04   05   06   07   08   09   10   11   12   13   14   15   16
static const float kLpgHoldS[16]   = { 3.0f,0.9f,4.0f,3.0f,3.0f,4.0f,6.0f,6.0f,1.2f,2.0f,1.2f,3.0f,0.8f,1.0f,2.5f,2.0f };  // sag while held (s)
static const float kLpgRelMs[16]   = { 220, 90, 320, 220, 240, 300, 420, 420, 110, 160, 110, 220,  80, 100, 200, 180  };  // fall after release (ms)

// ---- mute: PERF = sing, CHAT = speech only (no speech yet -> silent), SHH latched = quiet ----
static const float    kMuteRampMs   = 25.0f;
static volatile float muteTarget    = 0.0f;     // set by voice_set_mode(); boots muted until main decides
static float          muteEnv       = 0.0f;
static float          muteCoef      = 0.002f;

// ---- jack mask. Bit j-1 = panel jack Jj has a cable in it.
//      Panel order: J1 HARM, J2 PITCH, J3 VOICE, J4 VOWEL, J5 CLOCK, J6 GATE, J7 V/OCT, J8 OUT.
static const uint8_t  kJackVowel = 1u << 3;   // J4 VOWEL detect gates the RAW zone
static const uint8_t  kJackClk  = 1u << 4;
static const uint8_t  kJackGate = 1u << 5;
static const uint8_t  kJackVoct = 1u << 6;
static volatile uint8_t  jackMask   = 0;
static volatile bool     jackKnown  = true;    // rev 4: the jack detects are on this chip, always known
// ---- every knob and jack does something ----
// A4 is the V/OCT jack on this board (no 5th pot): pitch = PITCH knob x 2^(V/oct). The front end divides the jack
// by 100k / (1k + 150k + RV5 + 100k): 0.40 (RV5 = 0) .. 0.285 (RV5 = 100k), so ~0.33 with RV5 mid-travel, i.e.
// ~10 octaves across the ADC's 3.3 V. RV5 trims each unit to exactly 10.0 around that centre. (Until 0.9.6 this
// said 11.5, which needs RV5 at ~97k, the very end of its travel; unit 1 measured 10.005 untrimmed, Dec 18.)
static const float kOctPerAdcFs  = 10.0f;    // octaves per ADC full-scale (RV5 trims the hardware to this)
static const float kVibCents     = 12.0f;    // vibrato depth is baked in now (was the 5th pot)
// CLK jack (D0, via U8): rhythmic accent on the voice + harmonizer arpeggio + tempo for the face.
static const float kClkKickMs    = 150.0f;   // accent decay
static const float kClkWahDepth  = 0.12f;    // formant brightening on the beat (fraction of formant freq)
static const float kClkAccent    = 0.20f;    // level accent on the beat
static const bool  kClkArp       = true;     // clocked harmonizer plays its chord as an arpeggio
static const float kClkHoldS     = 4.0f;     // no pulse for this long -> clock considered absent
static bool           lastClk    = false;
static uint32_t       clkSinceEdge = 0xFFFFFFFFu, clkPeriod = 0;
static float          clkKick    = 0.0f, clkKickCoef = 0.001f;
static float          clkKickS   = 0.0f;   // clkKick with a ~3 ms rise (the instant +20% step clicked)
static int            arpStep    = 0;
static volatile uint32_t gateRises = 0;   // GATE rising edges while patched
static volatile uint32_t clkPulses = 0;      // rising edges seen (the main loop's director reads them)
static volatile bool  clkPresent = false;
// knob motion (ladder reset for the director): any pot moving past a deadband sets a sticky flag
static const float    kKnobDeadband = 0.03f;   // above pot/ADC jitter (~0.017), which would otherwise count as a touch and block the startle
static float          lastKnob[4] = {-1.f,-1.f,-1.f,-1.f};
static volatile bool  knobMoved = false;
// V4 blocks retained
VariableShapeOscillator src1, src2;   // saw/square source (V4 path)
Oscillator              sub;
WhiteNoise              breath;
Svf                     formant[3];   // parallel path (V4)
static float            driftLast[3] = {0.f, 0.f, 0.f};   // last drift value per formant (applied per block)
Svf                     outLP1, outLP2, outLP3;  // anti-hiss output low-pass (36 dB/oct)
DcBlock                 dcblock;
Oscillator              vibLfo;
SmoothRandomGenerator   vibWander, drift[3];
OnePole                 sourceLp;

static float sr = 48000.0f;
// ============================================================================
//  (1) ROSENBERG GLOTTAL SOURCE  — clean-room. Continuous phase accumulator.
//    open phase 0..Tp: 0.5*(1-cos(pi*p/Tp)) ; return Tp..Tp+Tn: cos(...); else 0
//    Strong low harmonics => body/warmth the saw source lacks.
// ============================================================================
struct Glottal {
    float phase = 0.f, inc = 0.f;
    void  SetFreq(float f){ inc = f / sr; }
    void  Reset(){ phase = 0.f; }
    float Process(float Tp, float Tn){
        phase += inc; if(phase >= 1.f) phase -= 1.f;
        float p = phase, y = 0.f;
        if(p < Tp)                y = 0.5f*(1.f - cosf((float)M_PI*p/Tp));
        else if(p < Tp+Tn)        y = cosf(((float)M_PI*0.5f)*(p-Tp)/Tn);
        return 2.f*y - 1.f;   // center around 0
    }
};
Glottal glot;
Glottal harm[3];   // harmonizer voices (glottal, warm)

// ============================================================================
//  (2) KLATT CASCADE RESONATOR — clean-room 2-pole (Klatt 1980).
//    y = A*x + B*y[-1] + C*y[-2] ; r=exp(-pi*BW/sr); B=2r cos(2pi F/sr); C=-r^2; A=1-B-C
//    Chain in SERIES (cascade) => no parallel beating/harshness on low voices.
// ============================================================================
struct KlattReson {
    float y1=0.f, y2=0.f, A=0.f, B=0.f, C=0.f;
    void Set(float F, float BW){
        float r = expf(-(float)M_PI*BW/sr);
        B = 2.f*r*cosf(2.f*(float)M_PI*F/sr);
        C = -(r*r);
        A = 1.f - B - C;
    }
    inline float Process(float x){
        float y = A*x + B*y1 + C*y2;
        y2 = y1; y1 = y;
        return y;
    }
};
KlattReson casc[5];
KlattReson throatRes;   // overtone whistle (very narrow, on a harmonic)
static float growlPh = 0.f, ringPh = 0.f, jitLp = 0.f, crushHold = 0.f; static uint32_t crushN = 0, rngX = 22222u;
static float chopOnset = 1.f;
static inline float Rnd11(){ rngX = rngX * 1664525u + 1013904223u; return (float)(int32_t)rngX * (1.0f / 2147483648.0f); }

// ============================================================================
//  PRESET — adds srcType (0=saw V4, 1=glottal) + tractType (0=parallel, 1=cascade)
//           + Tp/Tn (glottal shape). Everything else = V4.
// ============================================================================
struct VoicePreset {
    const char* name;
    float pitchHz;
    int   srcType;      // 0 = saw (V4), 1 = glottal
    int   tractType;    // 0 = parallel Svf (V4), 1 = Klatt cascade
    float Tp, Tn;       // glottal shape (open / return); tune per register
    // V4 source-side
    float shape, pw, detune, ensembleMix, subLvl, breathMix, tenseness;
    // tract / filter
    float formantShift, f1Weight, upperLift, res, sourceTiltHz, tiltVowelTrack, driftCents;
    // vibrato + level
    float vibHz, vibCents, level;
    // club engine additions (default 0 = off): whisper (voiced -> breath only), growl (period-doubling fry +
    // jitter), crush (bit + rate reduction), ring (ring mod at f0 x sqrt2), throat (overtone whistle), chop (gate hits)
    float whisper, growl, crush, ring, throat, chop;
};

static const VoicePreset kBank[] = {
// ============================================================================
//  VOICE BANK — the CLUB palette. Yuna is a grooving partner for dance music, so the VOICE knob is a
//  palette of vocal sounds rather than a cast of singers. Chosen by ear from offline auditions (WHISPER and 8-BIT
//  were dropped; 04 ALTO and 05 LOW are the earlier prototype's voices, unchanged).
//  CCW -> CW: human -> ensemble/eerie -> machine -> bass/fx.
// Last six columns are the engine additions: whisper, growl, crush, ring, throat, chop (0 = off).
//  CHOP needs GATE patched (each gate = a punchy "la/ya" hit); ACID's squelch comes alive with CLOCK patched.
// ============================================================================
// name           pitch  src tract Tp    Tn   | shape pw   det    ens   sub  brth tense| fShift f1W  upLft res  tilt   tVtr  drift| vibHz vibC level | whisp growl crush ring throat chop
  {"01 DIVA",     262.f, 1, 1, 0.36f,0.10f, 0.14f,0.50f,0.000f,0.00f,0.00f,0.03f,0.80f, 1.15f,0.90f,1.30f,0.80f,3800.f,1100.f, 8.f, 5.8f,30.f,0.85f, 0.f,0.f,0.f,0.f,0.f,0.f},
  {"02 POP CHOP", 262.f, 1, 0, 0.40f,0.16f, 0.14f,0.50f,0.000f,0.00f,0.00f,0.04f,0.55f, 1.30f,0.84f,1.50f,0.80f,4200.f,1200.f, 6.f, 5.6f, 6.f,0.85f, 0.f,0.f,0.f,0.f,0.f,0.85f},
  {"03 BREATH",   262.f, 1, 1, 0.52f,0.22f, 0.14f,0.50f,0.000f,0.00f,0.00f,0.22f,0.30f, 1.22f,0.86f,1.30f,0.78f,2600.f, 900.f,10.f, 5.0f, 8.f,0.85f, 0.15f,0.f,0.f,0.f,0.f,0.f},
  {"04 ALTO",196.f, 1, 0, 0.48f,0.14f, 0.20f,0.50f,0.000f,0.00f,0.00f,0.08f,0.50f, 1.14f,0.94f,1.10f,0.78f,2800.f, 900.f,11.f, 5.0f,10.f,0.85f, 0.f,0.f,0.f,0.f,0.f,0.f},
  {"05 LOW", 131.f, 1, 0, 0.58f,0.12f, 0.40f,0.50f,0.000f,0.00f,0.00f,0.06f,0.55f, 1.02f,1.08f,0.90f,0.78f,2400.f, 700.f,12.f, 4.4f,10.f,0.85f, 0.f,0.f,0.f,0.f,0.f,0.f},
  {"06 CHANT",    131.f, 1, 1, 0.62f,0.12f, 0.40f,0.50f,0.000f,0.00f,0.20f,0.03f,0.60f, 0.80f,1.10f,0.85f,0.78f,1600.f, 500.f, 6.f, 0.5f, 0.f,0.85f, 0.f,0.f,0.f,0.f,0.f,0.30f},
  {"07 CHOIR PAD",220.f, 0, 0, 0.45f,0.15f, 0.00f,0.95f,0.012f,0.80f,0.00f,0.06f,0.50f, 1.10f,0.95f,1.20f,0.78f,2800.f, 900.f,18.f, 5.0f,14.f,0.80f, 0.f,0.f,0.f,0.f,0.f,0.f},
  {"08 GHOST",    262.f, 0, 1, 0.45f,0.15f, 0.00f,0.50f,0.000f,0.00f,0.00f,0.04f,0.40f, 1.30f,0.90f,1.10f,0.78f,3000.f, 900.f,20.f, 3.2f,40.f,0.85f, 0.f,0.f,0.f,0.f,0.f,0.f},
  {"09 TALKBOX",  220.f, 0, 0, 0.45f,0.15f, 0.00f,0.95f,0.000f,0.00f,0.00f,0.00f,0.70f, 1.00f,1.20f,1.60f,0.92f,4500.f,1000.f, 2.f, 5.0f, 0.f,0.80f, 0.f,0.f,0.f,0.f,0.f,0.20f},
  {"10 VOCODER",  220.f, 0, 0, 0.45f,0.15f, 1.00f,0.50f,0.004f,0.30f,0.20f,0.00f,0.60f, 1.00f,1.00f,1.05f,0.80f,4000.f, 800.f, 0.f, 5.0f, 0.f,0.80f, 0.f,0.f,0.f,0.f,0.f,0.f},
  {"11 DAFT",     220.f, 0, 0, 0.45f,0.15f, 0.00f,0.95f,0.000f,0.00f,0.00f,0.00f,0.70f, 1.12f,1.00f,1.40f,0.84f,5000.f,1000.f, 0.f, 5.0f, 0.f,0.80f, 0.f,0.f,0.18f,0.f,0.f,0.f},
  {"12 THROAT",   196.f, 1, 1, 0.50f,0.12f, 0.20f,0.50f,0.000f,0.00f,0.00f,0.02f,0.60f, 0.95f,1.00f,1.00f,0.78f,2400.f, 700.f, 6.f, 4.5f, 6.f,0.85f, 0.f,0.f,0.f,0.f,0.55f,0.f},
  {"13 ACID",     220.f, 0, 0, 0.45f,0.15f, 0.00f,0.95f,0.000f,0.00f,0.00f,0.00f,0.70f, 1.20f,0.90f,1.80f,0.94f,5000.f,1200.f, 0.f, 5.0f, 0.f,0.80f, 0.f,0.f,0.f,0.f,0.f,0.50f},
  {"14 FORM BASS", 82.f, 0, 1, 0.45f,0.15f, 0.00f,0.95f,0.000f,0.00f,0.50f,0.00f,0.70f, 0.75f,1.10f,0.90f,0.78f,2000.f, 600.f, 4.f, 5.0f, 0.f,0.85f, 0.f,0.60f,0.f,0.f,0.f,0.40f},
  {"15 ALIEN",    262.f, 1, 0, 0.40f,0.16f, 0.14f,0.50f,0.000f,0.00f,0.00f,0.03f,0.55f, 1.30f,0.86f,1.40f,0.80f,3600.f,1100.f, 8.f, 6.0f,20.f,0.85f, 0.f,0.f,0.f,0.90f,0.f,0.f},
  {"16 RAVE LEAD",220.f, 0, 0, 0.45f,0.15f, 1.00f,0.25f,0.020f,0.90f,0.30f,0.00f,0.70f, 1.00f,1.00f,1.40f,0.80f,5000.f,1000.f,10.f, 5.0f,25.f,0.80f, 0.f,0.f,0.f,0.f,0.f,0.f},
};
static const int kNumVoices = sizeof(kBank)/sizeof(kBank[0]);

// Harmonizer chords: the Mutable Instruments Plaits chord set — same 11 chords, same order, same
// voicing (plaits/dsp/engine/chord_engine.cc, MIT): her note is the chord ROOT at the BOTTOM and the other
// three notes stack ABOVE her, exactly Plaits' intervals including its 1-cent chorus detunes. Plus OFF at
// fully CCW. Any harmony note that would land above kHarmCeilHz is folded down an octave (only happens in
// her top octave) so the synthetic glottal voices never go harsh/aliased up there.
// Values are semitones above her note (99 = slot unused). Slot 0 is OFF.
static const float kChord[12][3] = {
    { 99.f,  99.f,  99.f },    //  0 off (solo)          — fully CCW (narrow zone, kHarmOffZone)
    { 0.01f, 11.99f, 12.f },   //  1 OCT   Plaits 0 .01 11.99 12
    { 7.01f,  7.f,   12.f },   //  2 5     Plaits 0 7.01 7 12
    { 5.f,    7.f,   12.f },   //  3 sus4  Plaits 0 5 7 12
    { 3.f,    7.f,   12.f },   //  4 m     Plaits 0 3 7 12
    { 3.f,    7.f,   10.f },   //  5 m7    Plaits 0 3 7 10
    { 3.f,   10.f,   14.f },   //  6 m9    Plaits 0 3 10 14   — near 12 o'clock
    { 3.f,   10.f,   17.f },   //  7 m11   Plaits 0 3 10 17
    { 2.f,    9.f,   16.f },   //  8 69    Plaits 0 2 9 16
    { 4.f,   11.f,   14.f },   //  9 M9    Plaits 0 4 11 14
    { 4.f,    7.f,   11.f },   // 10 M7    Plaits 0 4 7 11
    { 4.f,    7.f,   12.f },   // 11 M     Plaits 0 4 7 12   — fully CW, as in Plaits
};
static const float kHarmCeilHz  = 2093.0f;  // C7: a harmony note above this folds down an octave
static const int   kNumChords   = 12;
static const float kHarmOffZone = 0.05f;   // bottom 5% of HARM travel = solo; the 11 chords share the rest
static const float kHarmLvlMs   = 8.0f;    // harmony voice fade in/out (no clicks, not a fade-to-silence of HER voice)
static const float kHarmGlideMs = 25.0f;   // interval slide when the chord changes (reads as sung)
static int   selChord = 0;
static float harmSemi[3] = {-12.f, -12.f, -12.f};   // gliding interval per voice (semitones)
static float harmLvl[3]  = {0.f, 0.f, 0.f};         // gliding level per voice
static float harmNorm    = 1.0f;                    // gliding chord-size normalizer
static float harmLvlCoef = 0.01f;
static float kSemiRatio[49];   // 2^(st/12) for st = -24..24, filled at init (no powf per sample)
static inline float SemiRatio(int st){ if(st < -24) st = -24; if(st > 24) st = 24; return kSemiRatio[st + 24]; }
static inline float SmallCentsRatio(float c){ return 1.0f + c * 0.00057762f; }   // 2^(c/1200) for |c| < ~30 cents

static const bool  kAutoAdvance  = true;
static const int   kFixedVoice   = 0;
static const float kVoiceHoldS   = 6.0f;
static const float kVoiceGlideMs = 100.0f;   // the type crossfade rides this too

enum Vowel { V_AH=0, V_EH, V_EE, V_OH, V_OO, V_COUNT };
static const float kVowelTable[V_COUNT][3] = {
    {730.f,1090.f,2440.f},{530.f,1840.f,2480.f},{270.f,2290.f,3010.f},
    {570.f,840.f,2410.f},{300.f,870.f,2240.f},
};
// cascade needs all 5 formants; extend table with F4/F5 (approx, from skill)
static const float kVowel5[V_COUNT][5] = {
    {730.f,1090.f,2440.f,3400.f,4000.f},{530.f,1840.f,2480.f,3500.f,4100.f},
    {270.f,2290.f,3010.f,3500.f,4200.f},{570.f,840.f,2410.f,3300.f,3900.f},
    {300.f,870.f,2240.f,3200.f,3800.f},
};
static const float kBW5[5] = {70.f,100.f,150.f,200.f,220.f};
static const float kAmpBase[3] = { 1.00f, 0.55f, 0.28f };
static const float kVowelHoldS   = 1.4f;
static const float kVowelGlideMs = 25.0f;   // vowel morph smoothing
static const float kPortamentoMs = 60.0f;   // default glide halved (120 -> 60, from player feedback); user-set via SHH hold + PITCH
static const float kGlideMinMs   = 2.0f;   // 'off' still keeps a 2 ms smoother so V/OCT ADC noise can't buzz the pitch
static const float kLegatoGapS   = 0.050f;   // gate low longer than this -> the next note lands on pitch (no slide)
static const float kSnapS        = 0.015f;   // snap window after such a gate, covers CV read up to ~15 ms late (main loop stalls)
static volatile float vibCentsSet = 12.0f;   // written by voice_set_vibrato()
static volatile float glideMsSet = 60.0f;   // written by voice_set_glide(), read per block
static float    glideMsCur  = -1.0f;
static uint32_t gLowN = 0, snapN = 0;
static bool     gPrevPin = false;
static const float kVibratoOnsetS  = 0.40f;
static const float kVibratoSwellS  = 0.7f;
static const float kVibWanderHz    = 0.7f;
static const float kVibRateWander  = 0.6f;
static const float kVibDepthWander = 0.35f;
static const float kDriftHz        = 0.35f;
static const float kOutGain        = 0.25f;
static const float kOutputTrim     = 5.0f;   // makeup gain after the clipper; rare peaks are rounded by the soft knee below; spoken lines are levelled separately (kReelGain)
static const float kPreLimitDrive  = 0.70f;  // headroom: keep worst-case combos in the clean range
static const float kLimThresh      = 0.90f;   // peak-limiter threshold
static const float kLimAtk         = 0.010f;  // fast attack (~2 ms)
static const float kLimRel         = 0.0002f; // slow release (~100 ms)
static float       limEnv          = 0.0f;    // limiter envelope state
static const float kAgcTarget      = 0.30f;    // auto-level target
static const float kAgcAtk         = 0.00012f; // ~170 ms (slow, won't chase vibrato)
static const float kAgcRel         = 0.00004f; // ~500 ms
static const float kAgcMinG        = 0.30f;    // gain clamp (don't over-boost quiet/noise)
static const float kAgcMaxG        = 2.50f;
static float       agcEnv          = 0.20f;
static const float kCascadeMakeup  = 0.17f;   // measured: raw cascade peaks ~3-5, this lands ~0.9

struct Live {
    float pitchHz, Tp, Tn, shape, pw, detune, ensembleMix, subLvl, breathMix, tenseness,
          formantShift, f1Weight, upperLift, res, sourceTiltHz, tiltVowelTrack,
          driftCents, vibHz, vibCents, level,
          whisper, growl, crush, ring, throat, chop,
          srcMix, tractMix;     // 0 = saw / parallel, 1 = glottal / cascade - glided, so types crossfade
};
static Live cur, tgt;
// positional VOICE blend (player request: mix between neighbouring voices). Each voice holds a plateau around its slot
// centre; between two slots every preset parameter (incl. srcMix/tractMix) blends by knob position. Serial 'm' toggles.
static volatile bool  gBlend    = true;
static const float    kPlateau  = 0.40f;
static volatile float gForceVoicePos = -1.f;   // test hook (serial 'p'): >= 0 overrides the VOICE position in slots
static int  curSrc=1, curTract=0, tgtSrc=1, tgtTract=0;   // kept for the preset table / init only

static float curFormant[5] = {800.f,1200.f,2800.f,3400.f,4000.f};
static float curPitch = 220.f;
static float vowelGlideCoef, pitchGlideCoef, voiceGlideCoef;
static float vibOnsetTimer=0.f, vowelTimer=0.f, voiceTimer=0.f;
// voice selector hysteresis (the type crossfade itself is just srcMix/tractMix gliding)
static const float kVoiceHyst   = 0.12f;   // fraction of one knob step the knob must travel past a boundary
static int   curVowel=V_AH, selVoice=0;
static bool  pitchAlt=false;

static inline float CentsToRatio(float c){ return powf(2.0f,c/1200.0f); }
static inline float GlideCoef(float ms){ float t=(ms*0.001f)*sr; if(t<1.f)t=1.f; return 1.0f-expf(-1.0f/t); }
static inline float VowelBrightness(int v){ float f2=kVowelTable[v][1]; float b=(f2-840.f)/(2290.f-840.f); return b<0?0:(b>1?1:b); }

static void LoadTarget(const VoicePreset& p){
    tgt.pitchHz=p.pitchHz; tgt.Tp=p.Tp; tgt.Tn=p.Tn; tgt.shape=p.shape; tgt.pw=p.pw;
    tgt.detune=p.detune; tgt.ensembleMix=p.ensembleMix; tgt.subLvl=p.subLvl;
    tgt.breathMix=p.breathMix; tgt.tenseness=p.tenseness; tgt.formantShift=p.formantShift;
    tgt.f1Weight=p.f1Weight; tgt.upperLift=p.upperLift; tgt.res=p.res;
    tgt.sourceTiltHz=p.sourceTiltHz; tgt.tiltVowelTrack=p.tiltVowelTrack;
    tgt.driftCents=p.driftCents; tgt.vibHz=p.vibHz; tgt.vibCents=p.vibCents; tgt.level=p.level;
    tgt.whisper=p.whisper; tgt.growl=p.growl; tgt.crush=p.crush; tgt.ring=p.ring; tgt.throat=p.throat; tgt.chop=p.chop;
    tgtSrc=p.srcType; tgtTract=p.tractType;
    tgt.srcMix = (float)p.srcType; tgt.tractMix = (float)p.tractType;
}
static inline void GlideLive(){
    float c=voiceGlideCoef; float* a=(float*)&cur; float* b=(float*)&tgt;
    for(int i=0;i<(int)(sizeof(Live)/sizeof(float));i++) a[i]+=(b[i]-a[i])*c;
}
// ---- reel audio (the face reel's own soundtrack, 48 kHz mono s16 from REEL.BIN) ----
// Main loop pushes 1,600 samples per video frame; this callback consumes them at the audio rate whether or not
// they are audible, so reelPlayed is the master clock the video follows. Mixed like the prototype's speech
// (kSpeechGain 0.30 against the voice's ~0.25 peaks); reelGain glides so mode changes never click.
static const uint32_t kReelRing = 16384;               // samples (0.34 s)
static int16_t reelRing[kReelRing];
static volatile uint32_t reelHead = 0, reelTail = 0;   // head: main loop, tail: audio IRQ
static volatile uint32_t reelPlayed = 0, reelUnderruns = 0;
static volatile bool     reelRunning = false;
static volatile float    reelTarget = 0.0f;
static float             reelGain = 0.0f, reelCoef = 0.002f;
static const float       kReelGain = 0.192f;   // 0.30 x 3.2 / 5.0 - spoken lines stay exactly as loud as before the voice bank changes

static const float kVowelRawZone = 0.08f, kRawMakeup = 0.55f;
// ---- SYLLABLES along the VOWEL knob's travel. With nothing patched
//      into VOWEL: the left 60% of the travel is the smooth AH-EH-EE-OH-OO morph, the next 32% are 7 stepped syllables, each
//      new GATE (or CLOCK pulse when no gate is patched) sung as consonant + AH, and the last 8% stays RAW. With a cable in
//      VOWEL the whole travel is the smooth morph as before, so CV sweeps never jump into consonants.
static const float kSylZone = 0.60f;          // where the syllables start (fraction of knob travel)
enum { C_L=0, C_N, C_M, C_Y, C_W, C_D, C_B, C_COUNT };
static const char* const kSylName[C_COUNT] = {"LA","NA","MA","YA","WA","DA","BA"};
// consonant locus F1/F2/F3 (Hz), transition into the vowel (s), murmur/closure before it (s), level during the onset, noise burst
struct Cons { float f1, f2, f3, trans, pre, preLvl, burst, burstHz; };
// /n/ and /d/ detail: 0 n F3-band amount, 1 d burst level, 2 d voicing rise (s), 3 n F1 open (s), 4 d F1 open (s),
// 5 n hum low-passed (1) or plain voice (0), 6 d burst top cut (Hz)
// 7 n mode (0 low-passed hum, 1 nasal resonances), 8 n nasal tail into the vowel (s), 9 spare, 10 n release (s)
static float kSylTune[16] = { 1.0f, 0.0f, 0.005f, 0.006f, 0.025f, 1.0f, 7000.f, 2.0f, 0.f, 1.0f, 0.002f, 0.f, 0.f, 0.f, 0.f, 0.f };   // chosen by ear: N23 + D2 (13, 14 off)
#ifdef VOICE_HARNESS
extern "C" void syl_tune(int i, float v){ kSylTune[i] = v; }
#endif
static Cons kCons[C_COUNT] = {
    // three families that move differently, so the seven read apart. Glides (L, Y, W) slide slowly from a
    // full locus; nasals (M, N) hum quietly first, then open fast; stops (B, D) close to near-silence, then snap
    // open in ~20 ms with a short LOW-passed thump (no hiss: an earlier 'tss' came from high-passed noise).
    { 360.f, 1000.f, 2600.f, 0.070f, 0.025f, 0.70f, 0.f,    0.f   }, // L  liquid: low F2, short voiced lead-in, medium glide
    { 250.f, 2100.f, 3000.f, 0.060f, 0.200f, 1.00f, 0.f,    0.f   }, // N  hum = the voice with 0.6-2 kHz cut (as in a recorded female 'nah'), then open; chosen by ear: N23
    { 250.f, 1000.f, 2300.f, 0.016f, 0.095f, 0.85f, 0.f,    0.f   }, // M  long quiet hum, lips closed: low F2
    { 250.f, 2300.f, 3000.f, 0.110f, 0.015f, 0.85f, 0.f,    0.f   }, // Y  slow glide down from EE
    { 300.f,  650.f, 2200.f, 0.110f, 0.015f, 0.80f, 0.f,    0.f   }, // W  slow glide up from OO
    { 300.f, 1800.f, 2900.f, 0.045f, 0.030f, 0.02f, 0.012f, 3000.f}, // D  silent closure, then voice sweeps F2 down from 1800, no tick; chosen by ear: D2
    { 300.f, 1000.f, 2300.f, 0.012f, 0.030f, 0.02f, 0.006f,  700.f}, // B  closure, then a fast snap; F2 from 800, darker thump
};
// per-consonant sweep: depth = how far from the vowel the consonant starts (1 = full locus), time = transition stretch.
// deeper again. The chirp came mostly from the formants creeping toward the locus (15 ms smoothing),
// which turned every onset into a slow up-and-down swoop; now they jump to the locus during the quiet closure/lead-in.
static const float kSweepDepth[C_COUNT] = { 0.90f, 1.00f, 1.00f, 0.80f, 0.95f, 1.00f, 1.00f };   // LA NA MA YA WA DA BA
static const float kSweepTime [C_COUNT] = { 1.00f, 1.00f, 1.00f, 1.00f, 1.00f, 1.00f, 1.00f };
#ifdef VOICE_HARNESS
extern "C" void syl_cons(int c, int f, float v){ float* p = &kCons[c].f1; p[f] = v; }
#endif
static int      selSyl = -1;                  // -1 = vowel morph zone
static uint32_t sylSince = 0xFFFFFFFFu;       // samples since the syllable was triggered
static float    sylHp = 0.f, sylLpN = 0.f, sylLp2 = 0.f;   // burst noise filters (+ top cut)
static float    nB1 = 0.f, nB2 = 0.f;   // /n/ F3 band input history
static float    sylBw = 0.f;   // /n/ opening formant widening, 0..1
static float    sylMurS = 0.f;   // smoothed murmur (closed-mouth) amount
static float    sylLvlS = 1.f;   // smoothed onset level (no steps = no clicks)
static volatile const char* sylLabel = 0;
// ---- face glitch metric: the glitch effect's intensity follows how much sound is coming through.
//      Her SINGING voice only (after the CHAT/SHH mute, before the reel's spoken lines): a fast and a slow level follower,
//      so a steady drone reads as calm and changes/accents read as energy, plus a count of note onsets (gate or clock).
static volatile float glFast = 0.f, glSlow = 0.f;
static volatile uint32_t glOnsets = 0;
static float rawMix = 0.f; static volatile bool rawActive = false;
static volatile float ctlKnob[5] = {0.f, 0.5f, 0.f, 0.f, 0.f};   // HARM, PITCH, VOICE, VOWEL, V/OCT (0..1)
static volatile uint32_t cpuCycles = 0, cpuBudget = 1, cpuPeak = 0;

extern "C" void voice_process(int32_t* out, int frames)
{
    const uint32_t t0 = DWT->CYCCNT;
    const size_t size = (size_t)frames * 2;
    // ---- PANEL KNOBS (read once per audio block) ----
        // ADC1 = HARM, ADC2 = PITCH, ADC3 = VOICE, ADC4 = VOWEL (knob + attenuverted CV), VOCT = V/OCT
    float kHarm  = ctlKnob[0];
    float kPitch = ctlKnob[1];
    float kVoice = ctlKnob[2];
    float kVowel = ctlKnob[3];
    float kVoct  = ctlKnob[4];
    const bool jackInfo = true;                       // rev 4: detects are local and always current
    if(jackInfo && !(jackMask & kJackVoct)) kVoct = 0.0f;       // no cable in V/OCT -> ignore the floating input
    { float kk[4] = {kPitch, kVowel, kVoice, kHarm};
      static const uint8_t kCvJack[4] = {1u << 1, kJackVowel, 1u << 2, 1u << 0};   // J2 PITCH, J4 VOWEL, J3 VOICE, J1 HARM
      for(int q=0;q<4;q++){ if(lastKnob[q] >= 0.f && !(jackMask & kCvJack[q]) && fabsf(kk[q]-lastKnob[q]) > kKnobDeadband) knobMoved = true;   // a patched CV is not a hand on the knob
                            lastKnob[q] = (lastKnob[q] < 0.f) ? kk[q] : lastKnob[q] + (kk[q]-lastKnob[q])*0.0005f; } }   // ~170 ms tracker: a 5 s sweep leads it by ~0.03
    // selector with hysteresis - the knob must move kVoiceHyst of a step past a boundary to switch
    { float pos = kVoice * kNumVoices;                                  // 0..N in "steps"
      if(gForceVoicePos >= 0.f) pos = gForceVoicePos;
      int vsel = selVoice;
      if(pos > selVoice + 1.0f + kVoiceHyst)      vsel = (int)(pos - kVoiceHyst);
      else if(pos < selVoice - kVoiceHyst)        vsel = (int)(pos + kVoiceHyst);
      if(vsel < 0) vsel = 0; if(vsel >= kNumVoices) vsel = kNumVoices - 1;
      if(!gBlend){ if(vsel != selVoice) { selVoice = vsel; LoadTarget(kBank[selVoice]); } }
      else {
        float p = pos - 0.5f; if(p < 0.f) p = 0.f; if(p > kNumVoices - 1) p = (float)(kNumVoices - 1);
        int i = (int)p; if(i >= kNumVoices - 1) i = kNumVoices - 2; float t = p - i;
        const float pl = kPlateau * 0.5f; t = (t <= pl) ? 0.f : (t >= 1.f - pl ? 1.f : (t - pl) / (1.f - 2.f * pl));
        t = t * t * (3.f - 2.f * t);
        static int lastI = -1; static float lastT = -1.f;
        if(i != lastI || fabsf(t - lastT) > 0.002f){ lastI = i; lastT = t;
          LoadTarget(kBank[i]); Live A = tgt; LoadTarget(kBank[i+1]); Live B = tgt;
          const float* pa = (const float*)&A; const float* pb = (const float*)&B; float* pt = (float*)&tgt;
          for(size_t q = 0; q < sizeof(Live)/sizeof(float); q++) pt[q] = pa[q] + (pb[q] - pa[q]) * t; }
        selVoice = t < 0.5f ? i : i + 1; } }
    // CONTINUOUS VOWEL MORPH. The knob position blends the formants of the two neighbouring vowels
    // (AH-EH-EE-OH-OO) instead of stepping between them; vowelGlideCoef is now only ADC smoothing.
    // RAW: the last kVowelRawZone of VOWEL travel (clockwise end) = no vowel, the bare source
    // (glottal/saw + chords) bypasses the tract. Only while nothing is patched into VOWEL, so CV glides never drop
    // out; with a cable in, that zone holds the last vowel (OO). The vowel morph uses the rest of the travel.
    const float vowelSpan = 1.0f - kVowelRawZone;
    float rawTgt = 0.f;
    if(!(jackMask & kJackVowel) && kVowel > vowelSpan) { float r = (kVowel - vowelSpan) / (kVowelRawZone * 0.5f); rawTgt = r > 1.f ? 1.f : r; }
    rawActive = rawTgt > 0.5f;
    // syllable zone (only with VOWEL unpatched; hysteresis like the VOICE selector)
    { const bool patched = (jackMask & kJackVowel) != 0;
      if(patched || kVowel < kSylZone - 0.01f || kVowel >= vowelSpan) selSyl = -1;
      else if(kVowel >= kSylZone){
          float pos = (kVowel - kSylZone) / (vowelSpan - kSylZone) * (float)C_COUNT;
          int c = selSyl < 0 ? (int)pos : selSyl;
          if(selSyl < 0 || pos > selSyl + 1.0f + kVoiceHyst || pos < selSyl - kVoiceHyst) c = (int)pos;
          if(c < 0) c = 0; if(c >= C_COUNT) c = C_COUNT - 1;
          selSyl = c; }
      sylLabel = selSyl >= 0 ? kSylName[selSyl] : 0;
      if(!patched) kVowel = kVowel < kSylZone ? kVowel / kSylZone : 0.0f;   // morph uses the left 60%; syllables sing AH
      else         kVowel = kVowel / vowelSpan; }
    if(kVowel > 1.f) kVowel = 1.f;
    float vpos  = kVowel * (float)(V_COUNT - 1); if(vpos < 0.f) vpos = 0.f; if(vpos > (float)(V_COUNT - 1)) vpos = (float)(V_COUNT - 1);
    int   vi0   = (int)vpos; if(vi0 > V_COUNT - 2) vi0 = V_COUNT - 2;
    float vfr   = vpos - (float)vi0;
    int   vwl   = (vfr < 0.5f) ? vi0 : vi0 + 1;     // nearest vowel (kept for anything that wants a label)
    float vTgt[5]; for(int n=0;n<5;n++) vTgt[n] = kVowel5[vi0][n] + (kVowel5[vi0+1][n] - kVowel5[vi0][n]) * vfr;
    // chord selector with hysteresis (same scheme as VOICE)
    { float pos = (kHarm < kHarmOffZone) ? (kHarm / kHarmOffZone)                                   // 0..1 = OFF
                                         : 1.0f + (kHarm - kHarmOffZone) / (1.0f - kHarmOffZone) * (float)(kNumChords - 1);
      int c = selChord;
      if(pos > selChord + 1.0f + kVoiceHyst)      c = (int)(pos - kVoiceHyst);
      else if(pos < selChord - kVoiceHyst)        c = (int)(pos + kVoiceHyst);
      if(c < 0) c = 0; if(c >= kNumChords) c = kNumChords - 1;
      selChord = c; }
    int   hmode = selChord;                                    // harmonizer chord
    int   nHarm = 0; for(int hh=0; hh<3; hh++) if(kChord[hmode][hh] < 90.f) nHarm++;
    float srcNorm = 1.0f / (1.0f + 0.5f*nHarm);   // target; harmNorm glides to it per sample
    // PITCH knob spans 4 octaves, C2 (65 Hz) .. C6 (1047 Hz); 12 o'clock = C4 (middle C).
    // ~75 degrees of turn per octave. V/oct adds on top; the sum is clamped to C1..C7 so the formant voice stays sane.
    // (player request: reach lower, darker): knob spans 5 octaves, C1 (33 Hz) .. C6 (1047 Hz)
    if(glideMsSet != glideMsCur){ glideMsCur = glideMsSet; pitchGlideCoef = GlideCoef(glideMsCur); }
    float knobPitchHz  = 32.70f * powf(2.0f, kPitch * 5.0f + kVoct * kOctPerAdcFs);
    if(knobPitchHz < 32.70f)   knobPitchHz = 32.70f;
    if(knobPitchHz > 2093.0f)  knobPitchHz = 2093.0f;
    float knobVibCents = vibCentsSet;   // user-set via SHH hold + VOICE (default kVibCents)

    // per-block filter/harmony setup (these move slowly; recomputing them every sample was the CPU hog)
    const float srcMixB   = cur.srcMix   < 0.f ? 0.f : (cur.srcMix   > 1.f ? 1.f : cur.srcMix);
    const float tractMixB = cur.tractMix < 0.f ? 0.f : (cur.tractMix > 1.f ? 1.f : cur.tractMix);
    const bool  needGlot = srcMixB   > 0.001f, needSaw  = srcMixB   < 0.999f;
    const bool  needCasc = tractMixB > 0.001f, needPar  = tractMixB < 0.999f;
    // during the /n/ opening, F2 and F3 are widened so their sweep doesn't ping each harmonic it passes (the 'beep')
    if(needCasc) for(int n=0;n<5;n++) casc[n].Set(curFormant[n], kBW5[n] * ((n == 1 || n == 2) ? 1.0f + kSylTune[14] * sylBw : 1.0f));
    if(needPar)  for(int n=0;n<3;n++){ float fc = curFormant[n] * SmallCentsRatio(driftLast[n] * cur.driftCents);
                                        formant[n].SetFreq(fc); formant[n].SetRes(n >= 1 ? cur.res / (1.0f + kSylTune[14] * sylBw) : cur.res); }
    // per-block interval glide. A voice entering from silence snaps to its note; an active
    // voice slides to the new interval. An unused slot keeps its last interval while it fades out.
    float harmFreq[3];
    { const float blkT = (kHarmGlideMs * 0.001f) * sr;
      const float bc   = 1.0f - expf(-(float)(size/2) / (blkT < 1.f ? 1.f : blkT));
      for(int hv=0; hv<3; hv++){
          float st = kChord[hmode][hv];
          if(st < 90.f){ while(st > 0.f && knobPitchHz * powf(2.0f, st * (1.0f/12.0f)) > kHarmCeilHz) st -= 12.0f; }   // fold the top octave
          if(st < 90.f){ if(harmLvl[hv] < 0.001f) harmSemi[hv] = st;
                         else harmSemi[hv] += (st - harmSemi[hv]) * bc; }
          harmFreq[hv] = powf(2.0f, harmSemi[hv] * (1.0f/12.0f));   // 3 powf per BLOCK, not per sample
      } }
    { float tiltHz = cur.sourceTiltHz + cur.tiltVowelTrack*(VowelBrightness(vi0) + (VowelBrightness(vi0+1) - VowelBrightness(vi0)) * vfr);   // morphed
      sourceLp.SetFrequency((tiltHz/sr) < 0.497f ? (tiltHz/sr) : 0.497f); }   // per block

    // breath scale vs pitch: 1 at >= 200 Hz, falls to 0.35 at C1
    const float breathPitchK = curPitch >= 200.f ? 1.0f : (curPitch <= 33.f ? 0.35f : 0.35f + 0.65f * (curPitch - 33.f) / 167.f);
    if(cur.throat > 0.001f){ static int thK = 0; static float thF = 0.f;   // wider (40 Hz) and steadier whistle
        float f0b = curPitch > 40.f ? curPitch : 40.f; float kf = curFormant[1] / f0b;
        if(thK == 0 || kf > thK + 0.9f || kf < thK - 0.9f) thK = (int)(kf + 0.5f);         // hysteresis: no harmonic hopping (chirp)
        if(thK < 3) thK = 3; if(thK > 16) thK = 16;
        float fh = f0b * thK; if(fh > 0.45f * sr) fh = 0.45f * sr;
        thF = thF <= 0.f ? fh : thF + (fh - thF) * 0.25f;                                   // glide between harmonics
        throatRes.Set(thF, 40.0f); }
    { const int vv = selVoice < 16 ? selVoice : 15;   // LPG character of this voice
      lpgHoldCoef = 1.0f - expf(-1.0f / (kLpgHoldS[vv] * 0.06f * sr));   // pluck: 3.0 -> 180 ms fall to sustain
      lpgRelCoef  = 1.0f - expf(-1.0f / (kLpgRelMs[vv] * 0.0005f * sr)); }
    { const bool gt = (jackMask & kJackGate) != 0; const float onsetS = 0.045f;   // chop: formants swoop up ("la/ya") after each gate
      chopOnset = (cur.chop > 0.001f && gt && sinceEdge < (uint32_t)(onsetS * sr)) ? 1.0f - cur.chop * 0.45f * (1.0f - sinceEdge / (onsetS * sr)) : 1.0f; }
    for(size_t i=0;i<size;i+=2)
    {
        GlideLive();

        curVowel = vwl;   // nearest vowel only; the formants below use the morphed targets

        // ---- CLK (board CLK_D -> D0): rising edge = beat ----
        { bool c = (CLK_PORT->IDR & CLK_PIN) != 0;
          if(c && !lastClk){ clkPeriod = clkSinceEdge; clkSinceEdge = 0; clkKick = 1.0f; arpStep++; clkPulses = clkPulses + 1; }
          lastClk = c;
          if(clkSinceEdge < 0xFFFFFFF0u) clkSinceEdge++;
          clkPresent = (clkSinceEdge < (uint32_t)(kClkHoldS * sr)) && (!jackInfo || (jackMask & kJackClk));   // v11
          clkKick -= clkKick * clkKickCoef; clkKickS += (clkKick - clkKickS) * 0.00149f; }
        float wah = 1.0f + kClkWahDepth * clkKickS;

        // syllables: a new gate (or a clock pulse when no gate is patched) starts the consonant
        float sylLvl = 1.0f, sylNoise = 0.0f, sylMur = 0.0f; bool sylFast = false;
        if(selSyl >= 0){
            const bool gp = (jackMask & kJackGate) != 0;
            const bool trig = gp ? ((GATE_PORT->IDR & GATE_PIN) != 0 && !lastGate) : (clkSinceEdge == 1);   // the CLK block above already counted this sample
            if(trig) sylSince = 0; else if(sylSince < 0xFFFFFFF0u) sylSince++;
        } else sylSince = 0xFFFFFFFFu;
        float fCons[3]; bool inCons = false;
        if(selSyl >= 0 && sylSince < (uint32_t)((kCons[selSyl].pre + 0.15f) * sr)){   // window follows the consonant's length
            const Cons& C = kCons[selSyl]; const float t = sylSince / sr;
            float u;                                                     // 0 = consonant locus .. 1 = vowel
            if(t < C.pre){ u = 0.f; sylLvl = C.preLvl;
                           if(selSyl == 1 || selSyl == 2){ const float fi = t < 0.035f ? t / 0.035f : 1.0f; sylLvl *= fi * (2.f - fi);
                               if(selSyl == 1) sylLvl *= kSylTune[9] + (1.0f - kSylTune[9]) * (t / C.pre); } }   // /n/ swells into the vowel   // the hum swells in (an instant start read as a 'b')
            else { const bool hard = (C.burst > 0.f || selSyl == 1 || selSyl == 2);
                   const float t0 = C.pre + (C.burstHz > 1200.f ? C.burst * 0.6f : 0.f);   // D voices just after its tick
                   u = (t - t0) / (C.trans * kSweepTime[selSyl]); if(u < 0.f) u = 0.f; if(u > 1.f) u = 1.f;
                   u = (selSyl == 1 && kSylTune[7] > 1.5f) ? u : (hard ? 1.f - (1.f - u) * (1.f - u) : u * u * (3.f - 2.f * u));   // /n/: near-linear F2 fall, as recorded   // nasals/stops leave the locus at once (a slow start was the 'l'/'w' glide)
                   sylLvl = C.preLvl + (1.0f - C.preLvl) * (u < 0.5f ? u * 2.0f : 1.0f);
                   if(C.burst > 0.f) sylLvl = u < 0.25f ? C.preLvl + (1.0f - C.preLvl) * u * 4.0f : 1.0f;
                   if(C.burstHz > 1200.f){ float r = (t - t0) / kSylTune[2]; r = r < 0.f ? 0.f : (r > 1.f ? 1.f : r);   // D: voicing swells in over ~12 ms
                                           sylLvl = C.preLvl + (1.0f - C.preLvl) * r * r * (3.f - 2.f * r); } }   // plosives ramp up from the (voiced) closure   // plosive: voicing starts after the burst
            // murmur: nasals and voiced stops hum through a closed mouth (only the low voice gets out), then open fast
            if(C.burst > 0.f || selSyl == 1 || selSyl == 2) sylFast = true;
            if(selSyl == 1 || selSyl == 2){ const float rel = selSyl == 1 ? kSylTune[10] : 0.020f;   // nasals only; stops start from a silent closure
                sylMur = t < C.pre ? 1.0f : (t < C.pre + rel ? 1.0f - (t - C.pre) / rel : 0.0f); }
            if(C.burst > 0.f && t >= C.pre && t < C.pre + C.burst){          // plosive burst: a few ms of filtered noise
                float n = breath.Process();
                const float a = 6.2831853f * C.burstHz / sr; const float aa = a / (1.0f + a);
                sylLpN += (n - sylLpN) * aa;
                const float bx = (t - C.pre) / C.burst; const float be = sinf(3.1415927f * bx);   // smooth rise and fall (the instant start clicked)
                float bn = sylLpN;                                         // B: low-passed puff
                if(C.burstHz > 1200.f){ static float h2 = 0.f; const float hp1 = n - sylLpN; h2 += (hp1 - h2) * aa; bn = (hp1 - h2) * 1.8f; }   // D: 2-pole high-pass, a crisp 't/d' tick
                { static float sylLp3 = 0.f; const float a2 = 6.2831853f * (C.burstHz > 1200.f ? kSylTune[6] : 4500.f) / sr, c2 = a2 / (1.0f + a2);
                  sylLp2 += (bn - sylLp2) * c2; sylLp3 += (sylLp2 - sylLp3) * c2; bn = sylLp3 * 1.6f; }   // 2-pole, makeup for the lost level                                                   // cut the burst above ~5 kHz (the 12-20 kHz part was the 'tss')
                sylNoise = bn * (C.burstHz < 1000.f ? 0.50f : kSylTune[1]) * be * be; }   // be^2: no corner at the start (no click on D); low-passed only, so it thumps instead of hissing
            const float fc[3] = { C.f1, C.f2, C.f3 };
            float u1 = u;   // F1 opens faster than F2/F3 for /n/ and /d/
            if((selSyl == 1 || C.burstHz > 1200.f) && t >= C.pre){       // (as in speech: the jaw drops quickly, the tongue tip
                float r = (t - C.pre) / (selSyl == 1 ? kSylTune[3] : kSylTune[4]); // glides); a slow F1 under a 30 ms F2 sweep made a dip
                r = r > 1.f ? 1.f : r; u1 = 1.f - (1.f - r) * (1.f - r); if(u1 < u) u1 = u; }
            for(int n=0;n<3;n++){ const float lc = vTgt[n] + (fc[n] - vTgt[n]) * kSweepDepth[selSyl]; fCons[n] = lc + (vTgt[n] - lc) * (n == 0 ? u1 : u); }   // narrower sweep (chirp)
            inCons = u < 1.0f;
        }
        // move formants toward target vowel (5 formants for cascade; first 3 used by parallel)
        for(int n=0;n<5;n++){ float t=(inCons && n<3 ? fCons[n]*cur.formantShift : vTgt[n]*cur.formantShift)*wah*chopOnset;
                              curFormant[n]+=(t-curFormant[n])*(inCons ? ((sylSince < (uint32_t)(0.012f * sr) || sylFast) ? 0.012f : 0.0035f) : vowelGlideCoef); }   // jump to the locus in ~2 ms at the onset (quiet, so no click), then follow the sweep closely (~6 ms); 0.00139 (15 ms) smeared every consonant into the same swoop

        float pitchTarget = knobPitchHz;   // pitch from ADC0 knob
        {   // legato glide: with GATE patched, a note that starts after the gate has been low > kLegatoGapS
          // jumps straight to pitch; connected notes still slide. No GATE = one continuous voice = always the glide.
          const bool gpin = (GATE_PORT->IDR & GATE_PIN) != 0;
          if(jackMask & kJackGate){
              if(!gpin){ if(gLowN < 0xFFFFFFF0u) gLowN++; }
              else { if(!gPrevPin && gLowN > (uint32_t)(kLegatoGapS * sr)) snapN = (uint32_t)(kSnapS * sr); gLowN = 0; }
          } else gLowN = 0;
          gPrevPin = gpin; }
        if(snapN){ snapN--; curPitch = pitchTarget; }
        else curPitch += (pitchTarget-curPitch)*pitchGlideCoef;

        float vibRatio=1.0f;
        if(knobVibCents>0.01f){
            vibOnsetTimer += 1.0f/sr;
            float swell=0.f;
            if(vibOnsetTimer>kVibratoOnsetS){ swell=(vibOnsetTimer-kVibratoOnsetS)/kVibratoSwellS; if(swell>1.f)swell=1.f; }
            float w=vibWander.Process();
            vibLfo.SetFreq(cur.vibHz + w*kVibRateWander);
            float depth=knobVibCents*(1.0f+w*kVibDepthWander);
            vibRatio=SmallCentsRatio(vibLfo.Process()*depth*swell);   // no powf per sample
        }
        jitLp += (Rnd11() - jitLp) * 0.002f;
        float f0 = curPitch * vibRatio * (1.0f + cur.growl * 0.9f * jitLp);

        // ---- SOURCE ----
        float s;
        {   // srcMix crossfades glottal and saw; a source at 0 weight is skipped (saves CPU)
            float sG = 0.f, sS = 0.f;
            if(needGlot){ glot.SetFreq(f0); sG = glot.Process(cur.Tp, cur.Tn); }
            // fix: DaisySP VariableShapeOscillator plays at the SYNC (slave) freq when sync is off; SetFreq alone left
            // the saw source stuck at its 220 Hz default, ignoring PITCH and V/OCT.
            if(needSaw) { src1.SetFreq(f0); src1.SetSyncFreq(f0); src1.SetWaveshape(cur.shape); src1.SetPW(cur.pw); sS = src1.Process(); }
            s = needGlot ? (needSaw ? sS + (sG - sS) * srcMixB : sG) : sS;
        }
        if(cur.ensembleMix > 0.001f){
            src2.SetFreq(f0*(1.0f+cur.detune)); src2.SetSyncFreq(f0*(1.0f+cur.detune)); src2.SetWaveshape(cur.shape); src2.SetPW(cur.pw);
            s = s*(1.0f-cur.ensembleMix*0.5f) + src2.Process()*(cur.ensembleMix*0.5f);
        }
        if(cur.subLvl > 0.001f){ sub.SetFreq(f0*0.5f); s += sub.Process()*cur.subLvl*0.6f; }

        // ---- HARMONIZER: extra glottal voices at chord intervals, shared tract ----
        int arpVoice = -1;
        if(kClkArp && clkPresent && nHarm > 0){ int k = arpStep % nHarm, seen = 0;
            for(int hv=0; hv<3; hv++) if(kChord[hmode][hv] < 90.f){ if(seen == k){ arpVoice = hv; break; } seen++; } }
        for(int hv=0; hv<3; hv++){
            float st = kChord[hmode][hv];
            float tl = 0.0f;
            if(st < 90.f) tl = (arpVoice < 0) ? 0.42f : (hv == arpVoice ? 0.55f : 0.0f);   // clocked: one voice per step
            harmLvl[hv] += (tl - harmLvl[hv]) * harmLvlCoef;                            // glided, no clicks
            if(harmLvl[hv] > 0.0001f){
                harm[hv].SetFreq(f0 * harmFreq[hv]);
                s += harm[hv].Process(cur.Tp, cur.Tn) * harmLvl[hv];
            }
        }
        s *= (1.0f + kClkAccent * clkKickS);
        harmNorm += (srcNorm - harmNorm) * harmLvlCoef;   // normalizer glides with the voice levels
        s *= harmNorm;   // normalize so a full chord doesn't slam the limiter
        s *= (0.6f + 0.9f*cur.tenseness);
        if(cur.growl > 0.001f){ growlPh += f0 * 0.5f / sr; if(growlPh >= 1.f) growlPh -= 1.f;   // every other cycle weaker = sub-octave fry
            s *= 1.0f - cur.growl * 0.75f * (growlPh < 0.5f ? 1.0f : 0.0f); }
        s *= 1.0f - cur.whisper;                                                               // whisper: voicing out, breath stays
        s += breath.Process()*cur.breathMix*breathPitchK;   // less breath at low pitch (the low end was hissy)
        s = sourceLp.Process(s);                       // cutoff set once per block (below the loop header)

        // ---- TRACT ----
        float voice;
        {   // tractMix crossfades cascade and parallel; a tract at 0 weight is skipped (saves CPU).
            // Coefficients were set once per block above.
            float vC = 0.f, vP = 0.f;
            if(needCasc){ float y = s; for(int n=0;n<5;n++) y = casc[n].Process(y); vC = y * kCascadeMakeup; }
            for(int n=0;n<3;n++) driftLast[n] = drift[n].Process();      // keep the drift generators ticking at sr
            if(needPar){
                float aMul[3] = { kAmpBase[0]*cur.f1Weight, kAmpBase[1]*cur.upperLift, kAmpBase[2]*cur.upperLift };
                for(int n=0;n<3;n++){ formant[n].Process(s); vP += formant[n].Band()*aMul[n]; }
            }
            voice = needCasc ? (needPar ? vP + (vC - vP) * tractMixB : vC) : vP;
            rawMix += (rawTgt - rawMix) * 0.0015f;                       // ~15 ms crossfade into / out of RAW
            if(rawMix > 0.0005f) voice += (s * kRawMakeup - voice) * rawMix;
        }

        sylLvlS += (sylLvl - sylLvlS) * (sylFast ? 0.0104f : 0.00139f);   // ~2 ms for nasals/stops (the 15 ms ramp blurred the release into an 'l')
        {   // murmur: a 2-pole low-pass (~320 Hz) while the mouth is closed, then the cutoff sweeps open to ~13 kHz.
          // Sweeping (not crossfading) keeps the hum and the vowel in phase, so there is no dip between them.
          static float m1 = 0.f, m2 = 0.f;
          sylMurS += (sylMur - sylMurS) * 0.0104f;
          const float fc = 320.f * exp2f(5.3f * (1.0f - sylMurS));
          const float a = 6.2831853f * (fc < 16000.f ? fc : 16000.f) / sr, c = a / (1.0f + a);
          m1 += (voice - m1) * c; m2 += (m1 - m2) * c;
          static float eV = 0.f, eM = 0.f;                                   // level match: the hum, and every step of the
          eV += (voice * voice - eV) * 0.004f; eM += (m2 * m2 - eM) * 0.004f;  // opening, sits at the vowel's own level (no dip, no bump)
          const bool nasNew = (selSyl == 1 && kSylTune[7] > 0.5f);
          if(sylMurS > 0.001f && !nasNew){ const float o = 1.0f - sylMurS, w = o * o * o * o;
              static float gH = 1.f;                                     // hum gain, measured while closed, eased out as it opens
              if(sylMurS > 0.95f){ float g = sqrtf((eV + 1e-9f) / (eM + 1e-9f)); g = g < 1.f ? 1.f : (g > 6.f ? 6.f : g); gH = g; }
              const float g = 1.0f + (gH - 1.0f) * sylMurS * sylMurS;
              float hum = (kSylTune[5] > 0.5f ? m2 : voice) * g;
              if(selSyl == 1){ static float b1 = 0.f, b2 = 0.f;   // /n/: ~2.6 kHz band of the voice under the hum
                  const float w0 = 6.2831853f * 2600.f / sr, al = sinf(w0) / (2.f * 3.0f), a0 = 1.f + al;
                  const float y = (al * voice - al * nB2 + 2.f * cosf(w0) * b1 - (1.f - al) * b2) / a0;   // RBJ band-pass, Q 3
                  nB2 = nB1; nB1 = voice; b2 = b1; b1 = y;
                  static float eB = 0.f; eB += (y * y - eB) * 0.004f;
                  float gb = sqrtf(eV * 0.05f / (eB + 1e-9f)); gb = gb > 40.f ? 40.f : gb;   // F3 band ~13 dB under the hum
                  hum += y * gb * kSylTune[0]; }
              voice = hum * (1.0f - w) + voice * w; }
          if(nasNew && kSylTune[7] > 1.5f && sylSince < (uint32_t)((kCons[1].pre + 0.20f) * sr)){
              // /n/ modelled on a recorded female "nah": the murmur is the voice itself (F1 parked at ~250 Hz)
              // with the 600-2000 Hz region cancelled (~35-45 dB in the recording) and 3-4 kHz pulled down; 2-3 kHz and
              // the low end are kept. Opening = fading the cuts out, so hum and vowel stay one continuous signal.
              static float s1a=0.f,s1b=0.f,s1x1=0.f,s1x2=0.f, s2a=0.f,s2b=0.f,s2x1=0.f,s2x2=0.f,
                           s3a=0.f,s3b=0.f,s3x1=0.f,s3x2=0.f, s4a=0.f,s4b=0.f,s4x1=0.f,s4x2=0.f;
              auto bpf = [&](float in, float f, float q, float& ya, float& yb, float& xa, float& xb){
                  const float w0 = 6.2831853f * f / sr, al = sinf(w0) / (2.f * q), a0 = 1.f + al;
                  const float y = (al * in - al * xb + 2.f * cosf(w0) * ya - (1.f - al) * yb) / a0;
                  xb = xa; xa = in; yb = ya; ya = y; return y; };
              float k = sylMurS;                                          // 1 = mouth closed, 0 = open
              { const float tN = sylSince / sr - kCons[1].pre;               // nasal tail: the vowel starts partly nasal, as in speech
                if(kSylTune[8] > 0.f && tN > 0.f && tN < kSylTune[8]){ const float tk = kSylTune[12] * (1.0f - tN / kSylTune[8]); if(tk > k) k = tk; } }
              float y = voice;
              y -= k * bpf(y, 800.f,  1.4f, s1a, s1b, s1x1, s1x2);
              y -= k * bpf(y, 1150.f, 1.4f, s2a, s2b, s2x1, s2x2);
              y -= k * bpf(y, 1600.f, 1.4f, s3a, s3b, s3x1, s3x2);
              y -= k * 0.9f * bpf(y, 3600.f, 2.0f, s4a, s4b, s4x1, s4x2);
              { static float d1 = 0.f, d2 = 0.f; const float tr = sylSince / sr - kCons[1].pre;   // the fast F1 jump makes the
                const float T = kSylTune[13];                                    // upper formants ring (a ~2.5-3 kHz 'beep'); a low-pass that
                const float fcd = (tr > 0.f && tr < T) ? 1500.f * exp2f(3.0f * tr / T) : 16000.f;   // opens 1.5 -> 12 kHz over T hides it
                const float wd = 6.2831853f * (fcd < 16000.f ? fcd : 16000.f) / sr, cd = wd / (1.0f + wd);
                d1 += (y - d1) * cd; d2 += (d1 - d2) * cd; if(tr > 0.f && tr < T) y = d2; }
              { const float tr = sylSince / sr - kCons[1].pre;               // the opening dips ~3 dB for ~6 ms as F1 jumps
                if(tr > 0.f && tr < kSylTune[11]) y *= 1.0f + 0.45f * sinf(3.1415927f * tr / kSylTune[11]); }   // over the harmonic gap: lift it
              { const float tr = sylSince / sr - kCons[1].pre;
                sylBw = (tr > -0.005f && tr < 0.060f) ? (tr < 0.f ? 1.f : 1.0f - tr / 0.060f) : 0.f; }
              voice = y; }
          else if(nasNew && sylSince < (uint32_t)((kCons[1].pre + 0.20f) * sr)){            // /n/ as nasal resonances: a ~270 Hz nasal pole plus a weak ~2.5 kHz
              static float p1a = 0.f, p1b = 0.f, p2a = 0.f, p2b = 0.f, x1 = 0.f, x2 = 0.f, e1 = 0.f, e2 = 0.f;   // band, nothing between
              auto bp = [&](float f, float q, float& ya, float& yb){ const float w0 = 6.2831853f * f / sr, al = sinf(w0) / (2.f * q), a0 = 1.f + al;
                  const float y = (al * voice - al * x2 + 2.f * cosf(w0) * ya - (1.f - al) * yb) / a0; yb = ya; ya = y; return y; };
              const float q1 = bp(270.f, 2.0f, p1a, p1b), q2 = bp(2500.f, 4.0f, p2a, p2b); x2 = x1; x1 = voice;
              e1 += (q1 * q1 - e1) * 0.004f; e2 += (q2 * q2 - e2) * 0.004f;
              float g1 = sqrtf(eV / (e1 + 1e-9f)), g2 = sqrtf(eV * 0.06f / (e2 + 1e-9f)); g1 = g1 > 40.f ? 40.f : g1; g2 = g2 > 40.f ? 40.f : g2;
              const float mur = q1 * g1 + q2 * g2;
              const float tN = sylSince / sr - kCons[1].pre;
              float tf = (kSylTune[8] > 0.f && tN > 0.f) ? 1.0f - tN / kSylTune[8] : 0.f; tf = tf < 0.f ? 0.f : tf;
              const float vow = voice * (1.0f - 0.45f * tf) + mur * 0.45f * tf;      // nasalised vowel onset (velum still closing)
              voice = mur * sqrtf(sylMurS) + vow * sqrtf(1.0f - sylMurS); } }   // equal-power: the two don't line up in phase, a straight mix dipped
        {   // sweep leveller: the consonant's formant sweep rings up to ~2x as it crosses the low harmonics (the pop
          // between syllables). At each syllable start, latch her level just before it, and hold the sweep to that level
          // until the vowel has opened. Plain vowels and RAW are never touched.
          static float eF = 0.f, eS = 0.f, eRef = 0.f, gL = 1.f;
          const float e2 = voice * voice;
          eF += (e2 - eF) * 0.00519f; eS += (e2 - eS) * 0.00052f;
          if(sylSince == 0) eRef = eS;
          if((selSyl == 1 || selSyl == 2) && sylSince == (uint32_t)(kCons[selSyl].pre * sr)) eRef = eS;   // nasals open at the hum's level
          float g = 1.0f;
          if(selSyl >= 0 && sylSince < (uint32_t)((kCons[selSyl].pre + 0.12f) * sr) && eF > eRef * 1.1f && eRef > 1e-9f) g = sqrtf(eRef * 1.1f / eF);
          const bool nLikeN = selSyl == 1 && kSylTune[15] < 0.5f;     // t15 = 1: /n/ levelled exactly like /m/
          const bool nasOpen = (selSyl == 1 || selSyl == 2) && sylSince >= (uint32_t)(kCons[selSyl].pre * sr)
                               && sylSince < (uint32_t)((kCons[selSyl].pre + (nLikeN ? 0.08f : 0.10f)) * sr);
          const float fillT = nLikeN ? 1.2f : 0.85f, fillMax = nLikeN ? 2.f : 3.f;   // /n/: hold the opening at the hum's level
          if(nasOpen && eF < eRef * fillT && eF > 1e-9f){ g = sqrtf(eRef * fillT / eF); if(g > fillMax) g = fillMax; }   // fill the dip as
          const bool nasAfter = nLikeN && !nasOpen && sylSince >= (uint32_t)(kCons[1].pre * sr) && sylSince < (uint32_t)((kCons[1].pre + 0.40f) * sr);
          if(nasAfter) g = 1.0f;                                         // then ease back to her natural vowel level over ~50 ms
          gL += (g - gL) * (nasOpen ? (nLikeN ? 0.0200f : 0.0100f) : (nasAfter ? 0.0004f : (g < gL ? 0.01379f : 0.00173f)));   // F1 leaves the hum and crosses the gap between harmonics
          voice *= gL; }
        voice = voice * sylLvlS + sylNoise * 0.6f;   // syllable onset
        if(cur.throat > 0.001f) voice += throatRes.Process(voice) * cur.throat * 0.35f;   // whistle riding the voice
        if(cur.ring > 0.001f){ ringPh += f0 * 1.41421f / sr; if(ringPh >= 1.f) ringPh -= 1.f;
            voice *= 1.0f - cur.ring + cur.ring * 2.0f * sinf(6.2831853f * ringPh); }
        voice = dcblock.Process(voice);
        voice *= cur.level;
        // AUTO-LEVEL (AGC): even out loudness across presets / vowels / notes toward a target
        { float mag = (voice < 0.f) ? -voice : voice;
          agcEnv += (mag - agcEnv) * ((mag > agcEnv) ? kAgcAtk : kAgcRel);
          float g = kAgcTarget / (agcEnv + 1e-4f);
          g = (g < kAgcMinG) ? kAgcMinG : ((g > kAgcMaxG) ? kAgcMaxG : g);
          voice *= g; }
        if(cur.crush > 0.001f){   // crush: sample-and-hold + coarse steps (after AGC)
            const uint32_t hold = 1u + (uint32_t)(cur.crush * 9.0f);
            if(++crushN >= hold){ crushN = 0; const float steps = 4.0f + (1.0f - cur.crush) * 120.0f;
                crushHold = floorf(voice * steps + 0.5f) / steps; }
            voice = crushHold; }
        // PEAK LIMITER: catch hot presets/combos transparently (below threshold = untouched)
        { float mag = (voice < 0.f) ? -voice : voice;
          limEnv += (mag - limEnv) * ((mag > limEnv) ? kLimAtk : kLimRel);
          if(limEnv > kLimThresh) voice *= kLimThresh / limEnv; }
        voice = SoftClip(voice * kPreLimitDrive);      // saturate FIRST...
        outLP1.Process(voice); voice = outLP1.Low();   // ...THEN low-pass to remove the clipper's HF distortion
        outLP2.Process(voice); voice = outLP2.Low();
        outLP3.Process(voice); voice = outLP3.Low();
        voice *= kOutGain;

        // ---- GATE (board GATE_D -> D1) ----
        bool g = (GATE_PORT->IDR & GATE_PIN) != 0;
        if(g && !lastGate){ sinceEdge = 0; if(jackMask & kJackGate) gateRises = gateRises + 1; }   // rising edge (counted for the PERF accent)
        lastGate = g;
        if(sinceEdge < 0xFFFFFFF0u) sinceEdge++;
        bool gated = (jackMask & kJackGate) != 0;   // rev 4: the GATE jack's own detect is on this chip and reliable,
                                                     // so unplugging returns to the free drone at once (v14's 4 s edge hold is gone)
        gateLive = gated;
        float gTarget = gated ? (g ? 1.0f : 0.0f) : 1.0f;
        gateEnv += (gTarget - gateEnv) * ((gTarget > gateEnv) ? gateAtkCoef : gateRelCoef);
        if(gated && lpgOn){   // low-pass gate
            if(sinceEdge < 2u) lpgEnv = lpgEnv < 0.35f ? 0.35f : lpgEnv;   // a new gate always speaks, even mid-release
            if(g && sinceEdge < (uint32_t)(0.012f * sr)) lpgEnv += (1.0f - lpgEnv) * lpgAtkCoef;      // ~3 ms rise
            else if(g) lpgEnv += (0.5f - lpgEnv) * lpgHoldCoef;                                       // pluck down to a 50% sustain while held (long gate = long note)
            else       lpgEnv -= lpgEnv * lpgRelCoef;                                                 // fall after release
            const float e = lpgEnv;
            // brightness: 2-pole low-pass sweeping ~250 Hz (closed) .. ~11 kHz (open), level follows e^1.4 like a vactrol
            const float fc = 250.0f * fastPow2(e * 5.45f);
            float w = 6.2831853f * fc / sr; if(w > 1.2f) w = 1.2f;
            const float a = w / (1.0f + w);
            lpgLp1 += (voice - lpgLp1) * a; lpgLp2 += (lpgLp1 - lpgLp2) * a;
            voice = lpgLp2 * (e * e * 0.55f + e * 0.45f) * (e > 0.0005f ? 1.0f : 0.0f) ;
        } else {
            lpgEnv = gated ? lpgEnv : 1.0f; lpgLp1 = lpgLp2 = voice;
            voice *= gateEnv;
        }
        if(cur.chop > 0.001f && gated){ const float tt = sinceEdge / sr;                  // chop: punchy hit, decays to a lower sustain
            const float sus = 1.0f - cur.chop * 0.75f;
            voice *= sus + (1.0f - sus) * expf(-tt * 9.0f); }

        // ---- mute (CHAT mode / SHH): short ramp, no click ----
        muteEnv += (muteTarget - muteEnv) * muteCoef;
        voice *= muteEnv;
        { const float m = voice < 0.f ? -voice : voice;   // glitch metric
          glFast += (m - glFast) * (m > glFast ? 0.004f : 0.0006f);                   // ~5 ms up / ~35 ms down
          glSlow += (m - glSlow) * 0.00005f;                                          // ~0.4 s
          if(muteEnv > 0.5f && ((gated && sinceEdge == 1) || (!gated && clkSinceEdge == 1))) glOnsets = glOnsets + 1; }
        { const float m = voice < 0.f ? -voice : voice;   // singing level for the sleep ladder
          singEnv += (m - singEnv) * ((m > singEnv) ? kEnvAtk : kEnvRel); }
        // the reel's soundtrack
        if(reelRunning){
            float r = 0.0f;
            if(reelHead != reelTail){ r = reelRing[reelTail & (kReelRing - 1)] * (1.0f / 32768.0f); reelTail = reelTail + 1; reelPlayed = reelPlayed + 1; }
            else reelUnderruns = reelUnderruns + 1;
            reelGain += (reelTarget - reelGain) * reelCoef;
            voice += r * kReelGain * reelGain;
        }

        // ---- output envelope follower (face level and the status line) ----
        { float mag = (voice < 0.f) ? -voice : voice;
          outEnv += (mag - outEnv) * ((mag > outEnv) ? kEnvAtk : kEnvRel); }

        // OUTPUT TRIM. v17 peaked around 1-1.5 Vpp at the jack (clipper ceiling x kOutGain 0.25 = a quarter
        // of the +-5 V the output stage can swing), well under Eurorack's ~10 Vpp. Trim AFTER the envelope
        // follower so the level the face reacts to is unchanged, and voice/speech keep their balance.
        voice *= kOutputTrim;
        { const float m = (voice < 0.f) ? -voice : voice;   // soft knee: above 0.8 FS, peaks round off
          if(m > 0.80f){ const float k = 0.80f + 0.19f * tanhf((m - 0.80f) / 0.19f); voice = (voice < 0.f) ? -k : k; } }   // instead of hitting the clamp
        if(voice >  0.99f) voice =  0.99f;   // DAC safety; the limiter keeps normal material well below this
        if(voice < -0.99f) voice = -0.99f;
        const int32_t sOut = (int32_t)(voice * 2147483647.0f);
        out[i] = sOut; out[i+1] = sOut;               // OUTL is the module output; OUTR is n/c
    }
    cpuCycles = DWT->CYCCNT - t0; if(cpuCycles > cpuPeak) cpuPeak = cpuCycles;
    cpuBudget = (uint32_t)((float)SystemCoreClock / sr * (float)frames);
}

extern "C" void voice_init(float sampleRate)
{
    sr = sampleRate;
    muteCoef = GlideCoef(kMuteRampMs);
    CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk; DWT->CYCCNT = 0; DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;   // CPU meter

    clkKickCoef = GlideCoef(kClkKickMs);
    gateAtkCoef = GlideCoef(kGateAtkMs);
    gateRelCoef = GlideCoef(kGateRelMs);
    lpgAtkCoef  = GlideCoef(3.0f);

    vowelGlideCoef=GlideCoef(kVowelGlideMs);
    pitchGlideCoef=GlideCoef(kPortamentoMs);
    voiceGlideCoef=GlideCoef(kVoiceGlideMs);
    harmLvlCoef=GlideCoef(kHarmLvlMs);
    for(int st=-24; st<=24; st++) kSemiRatio[st+24] = powf(2.0f, st/12.0f);

    selVoice = kAutoAdvance?0:kFixedVoice;
    LoadTarget(kBank[selVoice]); cur = tgt; curSrc=tgtSrc; curTract=tgtTract;
    curPitch = cur.pitchHz;

    src1.Init(sr); src1.SetFreq(cur.pitchHz); src1.SetWaveshape(cur.shape); src1.SetPW(cur.pw); src1.SetSync(false);
    src2.Init(sr); src2.SetFreq(cur.pitchHz); src2.SetWaveshape(cur.shape); src2.SetPW(cur.pw); src2.SetSync(false);
    sub.Init(sr);  sub.SetWaveform(Oscillator::WAVE_POLYBLEP_SAW); sub.SetFreq(cur.pitchHz*0.5f); sub.SetAmp(1.0f);
    glot.SetFreq(cur.pitchHz); glot.Reset();
    for(int hv=0;hv<3;hv++) harm[hv].Reset();
    breath.Init(); breath.SetAmp(1.0f);
    sourceLp.Init(); sourceLp.SetFilterMode(OnePole::FILTER_MODE_LOW_PASS); sourceLp.SetFrequency(cur.sourceTiltHz/sr);

    for(int n=0;n<3;n++){
        formant[n].Init(sr);
        formant[n].SetFreq(kVowelTable[V_AH][n]*cur.formantShift); formant[n].SetRes(cur.res); formant[n].SetDrive(0.0f);
    }
    for(int n=0;n<5;n++){ curFormant[n]=kVowel5[V_AH][n]*cur.formantShift; casc[n].Set(curFormant[n], kBW5[n]); }

    vibLfo.Init(sr); vibLfo.SetWaveform(Oscillator::WAVE_SIN); vibLfo.SetFreq(cur.vibHz); vibLfo.SetAmp(1.0f);
    vibWander.Init(sr); vibWander.SetFreq(kVibWanderHz);
    for(int n=0;n<3;n++){ drift[n].Init(sr); drift[n].SetFreq(kDriftHz); }
    dcblock.Init(sr);
    outLP1.Init(sr); outLP1.SetFreq(9000.f); outLP1.SetRes(0.15f);
    outLP2.Init(sr); outLP2.SetFreq(9000.f); outLP2.SetRes(0.15f);
    outLP3.Init(sr); outLP3.SetFreq(9000.f); outLP3.SetRes(0.15f);
}

extern "C" void voice_set_controls(const float k[5], uint8_t jacks)
{
    for(int i = 0; i < 5; i++) ctlKnob[i] = k[i];
    jackMask = jacks;
}

extern "C" void voice_set_glide(float ms) { glideMsSet = ms < kGlideMinMs ? kGlideMinMs : ms; }
extern "C" float voice_get_glide(void) { return glideMsSet; }
extern "C" void voice_set_vibrato(float cents) { vibCentsSet = cents < 0.f ? 0.f : (cents > 60.f ? 60.f : cents); }
extern "C" float voice_get_vibrato(void) { return vibCentsSet; }

extern "C" void voice_set_mode(bool sing) { muteTarget = sing ? 1.0f : 0.0f; }
extern "C" void voice_glitch_metric(float* fast, float* slow, uint32_t* onsets) { *fast = glFast; *slow = glSlow; *onsets = glOnsets; }
extern "C" bool voice_toggle_lpg(void) { lpgOn = !lpgOn; return lpgOn; }   // serial 'a'

static const char* const kChordName[12] = {"solo","OCT","5","sus4","m","m7","m9","m11","69","M9","M7","M"};
static const char* const kVowelName[V_COUNT] = {"AH","EH","EE","OH","OO"};

extern "C" void voice_get_status(voice_status_t* s)
{
    s->voice_name = kBank[selVoice].name;
    s->chord_name = kChordName[selChord];
    s->vowel_name = rawActive ? "RAW" : (sylLabel ? (const char*)sylLabel : kVowelName[curVowel]);
    s->pitch_hz   = curPitch;
    s->level      = outEnv;
    s->sing_level = singEnv;
    s->gate_live  = gateLive;
    s->clk_present= clkPresent;
    s->clk_pulses = clkPulses;
    s->cpu_pct    = 100.0f * (float)cpuCycles / (float)(cpuBudget ? cpuBudget : 1);
    s->knob_moved = knobMoved;
    s->onsets     = glOnsets;
    s->gate_rises = gateRises;
    s->clk_period_s = clkPeriod ? (float)clkPeriod / sr : 0.0f;
}
extern "C" bool voice_knob_event(void) { bool k = knobMoved; knobMoved = false; return k; }   // consumed by the director only

extern "C" uint32_t reel_space(void) { return kReelRing - (reelHead - reelTail); }
extern "C" void reel_push(const int16_t* a, int n)
{
    uint32_t h = reelHead;
    for(int i = 0; i < n; i++) reelRing[(h + i) & (kReelRing - 1)] = a[i];
    __DMB(); reelHead = h + n;
}
extern "C" uint32_t reel_played(void) { return reelPlayed; }
extern "C" uint32_t reel_underruns(void) { return reelUnderruns; }
extern "C" void reel_reset(void) { reelRunning = false; __DMB(); reelHead = reelTail = 0; reelPlayed = 0; }
extern "C" void reel_run(bool on) { reelCoef = GlideCoef(25.0f); reelRunning = on; }
extern "C" void reel_set_audible(bool on) { reelTarget = on ? 1.0f : 0.0f; }

extern "C" bool voice_toggle_blend(void) { gBlend = !gBlend; return gBlend; }
extern "C" void voice_force_voice(float pos) { gForceVoicePos = pos; }
extern "C" float voice_cpu_peak(bool reset) { float p = 100.0f * (float)cpuPeak / (float)(cpuBudget ? cpuBudget : 1); if(reset) cpuPeak = 0; return p; }
