#pragma once
#include <stdint.h>
enum {
    INDEX,
    PM_SRC,
    AMOUNT,
    DEPTH,
    PD_SRC,
    WAVE_A,
    WAVE_B,
    MIX,
    RATIO,
    FINE,
    ATTACK,
    DECAY,
    SUSTAIN,
    RELEASE,
    RATE,
    SHAPE,
    RESET,
    PM_MOD_SRC,
    PM_MOD,
    PARAMS
};
enum { NONE, O1, O2, O3, O4, E1, E2, E3, E4, L1, L2, L3, L4, VEL, KEY, X1, X2, X3, X4, SOURCES };
enum { SAW, SQUARE, IMPULSE, DOUBLE, HALF, SAME };
enum { FILTER_K35, FILTER_LADDER };
enum { ENV_NORMAL, ENV_SNAPPY, ENV_ANALOG };
/* Envelope stage selector for the UI-facing time and curve conversions. */
enum { ENV_STAGE_ATTACK, ENV_STAGE_DECAY, ENV_STAGE_RELEASE };
enum { PLAY_POLY, PLAY_MONO };
enum { STEAL_OLDEST, STEAL_QUIETEST };
/* Per-sound settings that are not indexed by operator. */
enum {
    FILTER_ON,
    FILTER_MODEL,
    CUTOFF,
    RESONANCE,
    DRIVE,
    CUT1_SRC,
    CUT2_SRC,
    CUT3_SRC,
    CUT4_SRC,
    CUT1_DEPTH,
    CUT2_DEPTH,
    CUT3_DEPTH,
    CUT4_DEPTH,
    ENV_MODE,
    PLAY_MODE,
    STEAL_MODE,
    LEGATO,
    GLIDE,
    SPREAD,
    BEND_RANGE,
    BEND_TARGETS,
    GLOBALS
};
enum { VOICES = 4, TICK = 32, FS = 44100 };
#define BANK_VERSION_V1 0x50525301u
#define BANK_VERSION 0x50525302u
#define BANK_CC_DEFAULT {1, 2, 11, 64}
typedef struct {
    int8_t v[PARAMS][4];
    int8_t g[GLOBALS];
} Patch;
typedef struct {
    int8_t v[17][4];
} PatchV1;
typedef struct {
    uint32_t version;
    PatchV1 slot[4];
} BankV1;
typedef struct {
    uint32_t version;
    Patch slot[4];
    uint8_t extcc[4];
} Bank;
extern const int16_t ratios[];
extern const int8_t minimum[PARAMS], maximum[PARAMS];
extern const int8_t gminimum[GLOBALS], gmaximum[GLOBALS];
void patch_defaults(Patch *p);
void bank_defaults(Bank *b);
int patch_valid(const Patch *p);
int bank_valid(const Bank *b);
/* 0 invalid, 1 a v2 bank, 2 a v1 bank migrated to v2. No platform access. */
int bank_decode(Bank *out, const void *raw, uint32_t len);
void factory(Patch *p, int slot);
void engine_init(const Patch *p);
void engine_set(const Patch *p);
void engine_note(int id, int midi, int velocity);
void engine_stop(void);
/* Bank-wide external controller map (X1..X4), raw CC input and 14-bit bend. */
void engine_cc_map(const uint8_t extcc[4]);
void engine_cc(int controller, int value);
void engine_bend(int value);
/* Decode one incoming MIDI packet as delivered by plat_midi_in (omni). */
void engine_midi(uint32_t pkt);
void engine_render(int32_t *lr, uint32_t n, uint32_t master);
int engine_count(void);
int duration_ms(int x);
int rate_centi(int x);
/* Shared UI/engine conversions: stage duration in ms for each envelope mode
 * (at least one control tick, rounded to whole ms) and the normalised stage
 * curve: attack rises 0->1, decay and release fall 1->0. */
int env_time_ms(int mode, int stage, int x);
float env_curve(int mode, int stage, float u);
/* Glide time in ms, 0 at Off and 2000 at 100. */
int glide_ms(int x);
float preview(const Patch *p, int i, float t, int lfo);
#ifdef PLAT_HOST
int engine_probe_x(int i);
int engine_probe_bend(void);
#endif
