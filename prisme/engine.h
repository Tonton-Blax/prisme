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
#define BANK_VERSION_V4 0x50525304u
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

/* ---------------- PRISME 03: 128 presets, v4 format and store protocol ----------------
 * v3 layout/budget in docs/budget-v3.md; P2.1 appends 17 bytes to the exact 137-byte v3
 * prefix (154 B/preset, 2 480 B group object) without renumbering any v3 field.
 * Store protocol runs over BankStoreIO (plat_store_* in the app; simulated A/B NOR
 * storage.c in unit tests), never directly on plat_*. */
#define BANK_SLOTS 128
#define BANK_GROUPS 8
#define GROUP_SLOTS 16
#define BANK_SETS 2
#define GROUP_MAGIC_V3 0x50524733u /* "PRG3" */
#define GROUP_MAGIC_V4 0x50524734u /* "PRG4" */
#define GROUP_FORMAT_VERSION_V3 3u
#define GROUP_FORMAT_VERSION_V4 4u
#define GROUP_MAGIC GROUP_MAGIC_V4
#define GROUP_FORMAT_VERSION GROUP_FORMAT_VERSION_V4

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
    int8_t v[PARAMS][4];          /* 76 B at 0: exact v2 prefix */
    int8_t g[GLOBALS];            /* 21 B at 76: exact v2 globals */
    int8_t msrc[MSRC_ROWS][4];    /* 12 B at 97: exact v3 msrc */
    int8_t mdepth[MSRC_ROWS][4];  /* 12 B at 109: exact v3 mdepth */
    int8_t fx[FX_PARAMS];         /* 8 B at 121: exact v3 fx */
    char name[8];                 /* 8 B at 129: exact v3 name (v3 prefix ends at 137) */
    int8_t env_vel[4];            /* 4 B at 137: ENV Velocity sensitivity -100..100 %, default 0 */
    int8_t env_key[4];            /* 4 B at 141: ENV Key Follow sensitivity -100..100 %, default 0 */
    int8_t lfo_rsrc[4];           /* 4 B at 145: LFO Rate source NONE or E1..X4, default NONE (OFF) */
    int8_t lfo_rdepth[4];         /* 4 B at 149: LFO Rate depth -100..100 % (+-4 octaves), default 0 */
    int8_t amp_vel;               /* 1 B at 153: Amp Velocity 0..100 %, default 100 */
} PatchV4;

typedef struct {
    uint32_t magic;     /* GROUP_MAGIC_V3 or GROUP_MAGIC_V4 */
    uint16_t version;   /* GROUP_FORMAT_VERSION_V3 or GROUP_FORMAT_VERSION_V4 */
    uint16_t group;     /* logical group 0..BANK_GROUPS-1 */
    uint32_t set;       /* physical set 0 or 1 */
    uint32_t gen;       /* content tag 1..0xFFFFFFFE */
} GroupHdr;

typedef struct {
    GroupHdr h;
    PatchV3 p[GROUP_SLOTS];
} GroupObjV3;

typedef struct {
    GroupHdr h;
    PatchV4 p[GROUP_SLOTS];
} GroupObjV4;

typedef struct {
    uint32_t version;     /* BANK_VERSION_V3 */
    uint32_t bytes;       /* sizeof(ManifestV3) = 52 */
    uint32_t active_set;  /* 0 or 1 */
    uint32_t gen;         /* tag watermark: every group_gen[g] < gen */
    uint8_t extcc[4];     /* bank-wide X1..X4 CC numbers, 0..119 */
    uint32_t group_gen[BANK_GROUPS];
} ManifestV3;

typedef struct {
    uint32_t version;     /* BANK_VERSION_V4 */
    uint32_t bytes;       /* sizeof(ManifestV4) = 52 */
    uint32_t active_set;  /* 0 or 1 */
    uint32_t gen;         /* tag watermark: every group_gen[g] < gen */
    uint8_t extcc[4];     /* bank-wide X1..X4 CC numbers, 0..119 */
    uint32_t group_gen[BANK_GROUPS];
} ManifestV4;

typedef struct {
    GroupObjV4 group[BANK_GROUPS];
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
} BankV4;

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
_Static_assert(sizeof(PatchV4) == 154, "PatchV4 is 154 bytes");
_Static_assert(offsetof(PatchV4, v) == 0 && offsetof(PatchV4, g) == 76 && offsetof(PatchV4, msrc) == 97 &&
               offsetof(PatchV4, mdepth) == 109 && offsetof(PatchV4, fx) == 121 && offsetof(PatchV4, name) == 129,
               "PatchV4 keeps exact 137-byte v3 prefix offsets");
_Static_assert(offsetof(PatchV4, env_vel) == 137 && offsetof(PatchV4, env_key) == 141 &&
               offsetof(PatchV4, lfo_rsrc) == 145 && offsetof(PatchV4, lfo_rdepth) == 149 &&
               offsetof(PatchV4, amp_vel) == 153, "PatchV4 appended field offsets");
_Static_assert(sizeof(GroupHdr) == 16 && sizeof(GroupObjV3) == 2208, "v3 group object layout");
_Static_assert(sizeof(GroupObjV4) == 2480 && offsetof(GroupObjV4, p) == 16, "v4 group object layout");
_Static_assert(sizeof(GroupObjV4) <= 3840, "group object fits PLAT_STORE_MAX");
_Static_assert(sizeof(ManifestV3) == 52 && sizeof(ManifestV4) == 52 &&
               offsetof(ManifestV4, extcc) == 16 && offsetof(ManifestV4, group_gen) == 20,
               "manifest layout");
_Static_assert(sizeof(BankV4) == 19956 && offsetof(BankV4, manifest_gen) == 19840 &&
               offsetof(BankV4, gen_alloc) == 19844 && offsetof(BankV4, group_gen) == 19848 &&
               offsetof(BankV4, flash_gen) == 19880 && offsetof(BankV4, extcc) == 19944 &&
               offsetof(BankV4, active_set) == 19948 && offsetof(BankV4, dirty) == 19949 &&
               offsetof(BankV4, migrated) == 19950 && offsetof(BankV4, degraded) == 19951 &&
               offsetof(BankV4, group_dirty) == 19952, "BankV4 RAM offsets");

void patch_v3_defaults(PatchV3 *p);      /* playable INIT defaults, routes OFF, FX mixes 0 */
int patch_v3_valid(const PatchV3 *p);
void patch_v3_from_v2(PatchV3 *out, const Patch *in, const char *name8);
void factory_v3(PatchV3 *out, int slot); /* slot 0..3 factory, 4..127 INIT (0..127 range) */

void patch_v4_defaults(PatchV4 *p);      /* playable INIT defaults, v3 routes/FX defaults, neutral v4 fields */
int patch_v4_valid(const PatchV4 *p);
void patch_v4_from_v3(PatchV4 *out, const PatchV3 *in); /* exact 137 B v3 prefix + neutral v4 defaults */
void patch_v4_from_v2(PatchV4 *out, const Patch *in, const char *name8);
void factory_v4(PatchV4 *out, int slot); /* slot 0..3 factory, 4..127 INIT (0..127 range), neutral v4 fields */
int bank_v4_ram_valid(const BankV4 *b);
void bank_v4_touch_group(BankV4 *b, uint32_t g);
void bank_v4_touch_cc(BankV4 *b);
/* Load from native store without EVER writing flash. Returns 4 native v4 (see degraded),
 * 3 v3 migrated (all 128 v3 presets + CCs preserved in RAM, active_set from v3 manifest so the
 * first SAVE targets the inactive set), 1 v2 migrated, 2 v1 migrated, 0 factory/INIT defaults. */
int bank_v4_load_io(BankV4 *b, const BankStoreIO *io);
/* Explicit SAVE only (main loop). Writes v4 groups to inactive set, v4 manifest LAST.
 * Returns 1 saved, 0 clean nothing-to-save, < 0 error
 * (-1 group write failed, -2 manifest write failed, -3 invalid RAM state). */
int bank_v4_save_io(BankV4 *b, const BankStoreIO *io);
uint32_t bank_v4_group_object(uint32_t set, uint32_t g);
void engine_init_v3(const PatchV3 *p);
void engine_set_v3(const PatchV3 *p);
void engine_init_v4(const PatchV4 *p); /* P2.2/P2.3: ENV/Amp/LFO Rate; neutral defaults are PCM-identical */
void engine_set_v4(const PatchV4 *p);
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
