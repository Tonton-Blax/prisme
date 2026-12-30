#pragma once
#include <stdint.h>
#include <stddef.h>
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
#define BANK_VERSION_V2 0x50525302u
#define BANK_VERSION BANK_VERSION_V2 /* v2 Bank (4 slots): legacy decode helpers */
#define BANK_VERSION_V3 0x50525303u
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

/* ---------------- PRISME 03 lot 11: 128 presets, format v3 and store protocol ----------------
 * Layout and budget measured in docs/budget-v3.md. Store protocol runs over BankStoreIO
 * (plat_store_* in the app; simulated A/B NOR storage.c in unit tests), never directly on plat_*. */
#define BANK_SLOTS 128
#define BANK_GROUPS 8
#define GROUP_SLOTS 16
#define BANK_SETS 2
#define GROUP_MAGIC 0x50524733u /* "PRG3" */
#define GROUP_FORMAT_VERSION 3u

enum { MSRC_RATIO = 0, MSRC_FINE = 1, MSRC_LEVEL = 2, MSRC_ROWS = 3 };
enum {
    FX_CH_RATE = 0, FX_CH_DEPTH, FX_CH_WIDTH, FX_CH_MIX,
    FX_PL_SIZE, FX_PL_DECAY, FX_PL_TONE, FX_PL_MIX, FX_PARAMS
};

typedef struct {
    int8_t v[PARAMS][4];          /* 76 B at 0: exact v2 prefix */
    int8_t g[GLOBALS];            /* 21 B at 76: exact v2 globals (four cutoff routes unchanged) */
    int8_t msrc[MSRC_ROWS][4];    /* 12 B at 97: OFF (NONE) or control sources E1..X4 */
    int8_t mdepth[MSRC_ROWS][4];  /* 12 B at 109: Ratio -24..24 ST, Fine -100..100 ct, Level -100..100 % */
    int8_t fx[FX_PARAMS];         /* 8 B at 121: chorus Rate/Depth/Width/Mix, plate Size/Decay/Tone/Mix (0..100) */
    char name[8];                 /* 8 B at 129: space-padded printable ASCII 0x20..0x7E, fixed length */
} PatchV3;

typedef struct {
    uint32_t magic;     /* GROUP_MAGIC */
    uint16_t version;   /* GROUP_FORMAT_VERSION */
    uint16_t group;     /* logical group 0..BANK_GROUPS-1 */
    uint32_t set;       /* physical set 0 or 1 */
    uint32_t gen;       /* content tag 1..0xFFFFFFFE */
} GroupHdr;

typedef struct {
    GroupHdr h;
    PatchV3 p[GROUP_SLOTS];
} GroupObj;

typedef struct {
    uint32_t version;     /* BANK_VERSION_V3 */
    uint32_t bytes;       /* sizeof(ManifestV3) = 52 */
    uint32_t active_set;  /* 0 or 1 */
    uint32_t gen;         /* tag watermark: every group_gen[g] < gen */
    uint8_t extcc[4];     /* bank-wide X1..X4 CC numbers, 0..119 */
    uint32_t group_gen[BANK_GROUPS];
} ManifestV3;

typedef struct {
    GroupObj group[BANK_GROUPS];
    uint32_t manifest_gen;
    uint32_t gen_alloc;
    uint32_t group_gen[BANK_GROUPS];
    uint32_t flash_gen[BANK_SETS][BANK_GROUPS];
    uint8_t extcc[4];
    uint8_t active_set;
    uint8_t dirty;
    uint8_t migrated;
    uint8_t degraded;
    uint32_t group_dirty;
} BankV3;

typedef struct {
    int (*load)(uint32_t obj, void *dst, uint32_t max);
    int (*size)(uint32_t obj);
    int (*head)(uint32_t obj, void *dst, uint32_t n);
    int (*save)(uint32_t obj, const void *src, uint32_t len);
} BankStoreIO;

_Static_assert(sizeof(PatchV3) == 137, "PatchV3 is 137 bytes");
_Static_assert(offsetof(PatchV3, g) == 76 && offsetof(PatchV3, msrc) == 97, "PatchV3 v2 prefix offsets");
_Static_assert(offsetof(PatchV3, mdepth) == 109 && offsetof(PatchV3, fx) == 121 && offsetof(PatchV3, name) == 129,
               "PatchV3 v3 field offsets");
_Static_assert(sizeof(GroupHdr) == 16 && sizeof(GroupObj) == 2208, "group object layout");
_Static_assert(sizeof(GroupObj) <= 3840, "group object fits PLAT_STORE_MAX");
_Static_assert(sizeof(ManifestV3) == 52 && offsetof(ManifestV3, extcc) == 16 && offsetof(ManifestV3, group_gen) == 20,
               "manifest layout");
_Static_assert(sizeof(BankV3) == 17780 && offsetof(BankV3, extcc) == 17768, "BankV3 RAM size and extcc offset");

void patch_v3_defaults(PatchV3 *p);      /* playable INIT defaults, routes OFF, FX mixes 0 */
int patch_v3_valid(const PatchV3 *p);
void patch_v3_from_v2(PatchV3 *out, const Patch *in, const char *name8);
void factory_v3(PatchV3 *out, int slot); /* slot 0..3 factory, 4..127 INIT (0..127 range) */
int bank_v3_ram_valid(const BankV3 *b);
void bank_v3_touch_group(BankV3 *b, uint32_t g);
void bank_v3_touch_cc(BankV3 *b);
/* Load from native store without EVER writing flash. Returns 3 native v3 (see degraded),
 * 1 v2 migrated, 2 v1 migrated, 0 factory/INIT defaults in RAM. */
int bank_v3_load_io(BankV3 *b, const BankStoreIO *io);
/* Explicit SAVE only (main loop). Returns 1 saved, 0 clean nothing-to-save, < 0 error
 * (-1 group write failed, -2 manifest write failed, -3 invalid RAM state). */
int bank_v3_save_io(BankV3 *b, const BankStoreIO *io);
uint32_t bank_v3_group_object(uint32_t set, uint32_t g);
void engine_init_v3(const PatchV3 *p);
void engine_set_v3(const PatchV3 *p);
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
int engine_probe_chorus_phase(void);
int engine_probe_chorus_write(void);
int engine_probe_x(int i);
int engine_probe_bend(void);
#endif
