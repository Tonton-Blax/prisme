#include <string.h>
#include "app.h"
#include "engine.h"
#include "fastmath.h"
#include "filter.h"
#include "fx_chorus.h"
#include "fx_plate.h"

#ifndef PRISME_BENCH_FILTER
#define PRISME_BENCH_FILTER 0
#endif
#ifndef PRISME_BENCH_CASCADE
#define PRISME_BENCH_CASCADE 0
#endif

/* Hundredths of the fundamental. Shape and ratio detents never accelerate. */
const int16_t ratios[] = {25,  50,  75,  100, 125, 150, 175,  200,  250, 300,
                          350, 400, 500, 600, 700, 800, 1000, 1200, 1600};
const int8_t minimum[] = {-100, 0, 0, -100, 0, 0, 0, 0, 0, -99, 0, 0, 0, 0, 0, 0, 0, 0, -100};
/* PM Source accepts the full catalogue; PD keeps the v1 source set (up to L4). */
const int8_t maximum[] = {100, X4, 100, 100, 12, 4, 5, 100, 18, 99, 100, 100, 100, 100, 100, 3, 1, X4, 100};
const int8_t gminimum[GLOBALS] = {0, 0, 0, 0, 0, 0, 0, 0, 0, -100, -100, -100, -100, 0, 0, 0, 0, 0, 0, 0, 0};
const int8_t gmaximum[GLOBALS] = {1, 1, 100, 100, 100, X4, X4, X4, X4, 100, 100, 100, 100,
                                  2, 1, 1, 1, 100, 100, 48, 15};
/* v1 had 17 operator parameters and no bank-wide CC slots. */
static const int8_t v1_minimum[17] = {-100, 0, 0, -100, 0, 0, 0, 0, 0, -99, 0, 0, 0, 0, 0, 0, 0};
static const int8_t v1_maximum[17] = {100, 12, 100, 100, 12, 4, 5, 100, 18, 99, 100, 100, 100, 100, 100, 3, 1};

static int control_source(int s)
{
    return s == NONE || (s >= E1 && s <= X4);
}

void patch_defaults(Patch *p)
{
    *p = (Patch){0};
    p->g[FILTER_ON] = 0;
    p->g[FILTER_MODEL] = FILTER_K35;
    p->g[CUTOFF] = 100;
    p->g[RESONANCE] = 0;
    p->g[DRIVE] = 0;
    for (int i = 0; i < 4; i++) {
        p->g[CUT1_SRC + i] = NONE;
        p->g[CUT1_DEPTH + i] = 0;
    }
    p->g[ENV_MODE] = ENV_NORMAL;
    p->g[PLAY_MODE] = PLAY_POLY;
    p->g[STEAL_MODE] = STEAL_OLDEST;
    p->g[LEGATO] = 0;
    p->g[GLIDE] = 0;
    p->g[SPREAD] = 0;
    p->g[BEND_RANGE] = 2;
    p->g[BEND_TARGETS] = 15;
    for (int i = 0; i < 4; i++) {
        p->v[PM_MOD_SRC][i] = NONE;
        p->v[PM_MOD][i] = 0;
    }
}

int patch_valid(const Patch *p)
{
    for (int j = 0; j < PARAMS; j++)
        for (int i = 0; i < 4; i++) {
            int x = p->v[j][i];
            if (x < minimum[j] || x > maximum[j])
                return 0;
            if (j == PM_MOD_SRC && !control_source(x))
                return 0;
        }
    for (int j = 0; j < GLOBALS; j++) {
        int x = p->g[j];
        if (x < gminimum[j] || x > gmaximum[j])
            return 0;
        if (j >= CUT1_SRC && j <= CUT4_SRC && !control_source(x))
            return 0;
    }
    return 1;
}

void bank_defaults(Bank *b)
{
    static const uint8_t cc[4] = BANK_CC_DEFAULT;
    b->version = BANK_VERSION;
    for (int k = 0; k < 4; k++)
        factory(&b->slot[k], k);
    memcpy(b->extcc, cc, sizeof b->extcc);
}

int bank_valid(const Bank *b)
{
    if (b->version != BANK_VERSION)
        return 0;
    for (int i = 0; i < 4; i++)
        if (b->extcc[i] > 119)
            return 0;
    for (int k = 0; k < 4; k++)
        if (!patch_valid(&b->slot[k]))
            return 0;
    return 1;
}

int bank_decode(Bank *out, const void *raw, uint32_t len)
{
    static const uint8_t cc[4] = BANK_CC_DEFAULT;
    if (!out || !raw || len < 4)
        return 0;
    uint32_t version;
    memcpy(&version, raw, sizeof version);
    if (version == BANK_VERSION) {
        if (len != sizeof(Bank))
            return 0;
        Bank tmp;
        memcpy(&tmp, raw, sizeof tmp);
        if (!bank_valid(&tmp))
            return 0;
        *out = tmp;
        return 1;
    }
    if (version == BANK_VERSION_V1) {
        if (len != sizeof(BankV1))
            return 0;
        BankV1 old;
        memcpy(&old, raw, sizeof old);
        for (int k = 0; k < 4; k++)
            for (int j = 0; j < 17; j++)
                for (int i = 0; i < 4; i++) {
                    int x = old.slot[k].v[j][i];
                    if (x < v1_minimum[j] || x > v1_maximum[j])
                        return 0;
                }
        Bank tmp;
        tmp.version = BANK_VERSION;
        for (int k = 0; k < 4; k++) {
            patch_defaults(&tmp.slot[k]);
            for (int j = 0; j < 17; j++)
                for (int i = 0; i < 4; i++)
                    tmp.slot[k].v[j][i] = (int8_t)old.slot[k].v[j][i];
        }
        memcpy(tmp.extcc, cc, sizeof tmp.extcc);
        if (!bank_valid(&tmp))
            return 0;
        *out = tmp;
        return 2;
    }
    return 0;
}

void factory(Patch *p, int slot)
{
    patch_defaults(p);
    if (slot == 0) {
        /* GLASS: clear attack, open K35, velocity on the index and key tracking. */
        p->v[INDEX][0] = 32;
        p->v[INDEX][2] = 18;
        p->v[PM_SRC][0] = O2;
        p->v[PM_SRC][1] = O3;
        p->v[PM_SRC][2] = O4;
        p->v[PM_SRC][3] = O1;
        p->v[AMOUNT][0] = 9;
        p->v[AMOUNT][2] = 12;
        p->v[PD_SRC][0] = E2;
        p->v[PD_SRC][1] = L2;
        p->v[PD_SRC][2] = E4;
        p->v[PD_SRC][3] = L4;
        p->v[WAVE_A][0] = SAW;
        p->v[WAVE_A][1] = SQUARE;
        p->v[WAVE_A][2] = HALF;
        p->v[WAVE_A][3] = IMPULSE;
        p->v[WAVE_B][0] = SAME;
        p->v[WAVE_B][1] = SAME;
        p->v[WAVE_B][2] = SAME;
        p->v[WAVE_B][3] = SAME;
        p->v[MIX][0] = 76;
        p->v[MIX][2] = 32;
        p->v[RATIO][0] = 3;
        p->v[RATIO][1] = 7;
        p->v[RATIO][2] = 3;
        p->v[RATIO][3] = 11;
        p->v[FINE][2] = 4;
        p->v[ATTACK][0] = 4;
        p->v[ATTACK][1] = 1;
        p->v[ATTACK][2] = 7;
        p->v[ATTACK][3] = 1;
        p->v[DECAY][0] = 72;
        p->v[DECAY][1] = 59;
        p->v[DECAY][2] = 68;
        p->v[DECAY][3] = 48;
        p->v[SUSTAIN][0] = 61;
        p->v[SUSTAIN][1] = 15;
        p->v[SUSTAIN][2] = 28;
        p->v[SUSTAIN][3] = 5;
        p->v[RELEASE][0] = 61;
        p->v[RELEASE][1] = 48;
        p->v[RELEASE][2] = 58;
        p->v[RELEASE][3] = 43;
        p->v[RATE][0] = 39;
        p->v[RATE][1] = 54;
        p->v[RATE][2] = 47;
        p->v[RATE][3] = 63;
        p->v[SHAPE][1] = 1;
        p->v[SHAPE][3] = 1;
        p->v[PM_MOD_SRC][0] = VEL;
        p->v[PM_MOD][0] = 100;
        p->g[FILTER_ON] = 1;
        p->g[FILTER_MODEL] = FILTER_K35;
        p->g[CUTOFF] = 86;
        p->g[RESONANCE] = 18;
        p->g[DRIVE] = 0;
        p->g[CUT1_SRC] = KEY;
        p->g[CUT1_DEPTH] = 50;
    } else if (slot == 1) {
        /* FLINT: mono Ladder bass, Snappy envelope, legato and short glide. */
        p->v[INDEX][0] = 50;
        p->v[PM_SRC][0] = O2;
        p->v[PD_SRC][0] = E1;
        p->v[WAVE_A][0] = SAW;
        p->v[WAVE_B][0] = SAME;
        p->v[AMOUNT][0] = 6;
        p->v[DEPTH][0] = 15;
        p->v[MIX][0] = 100;
        p->v[MIX][1] = 35;
        p->v[MIX][2] = 60;
        p->v[RATIO][0] = 3;
        p->v[RATIO][1] = 3;
        p->v[RATIO][2] = 1;
        p->v[ATTACK][0] = 1;
        p->v[ATTACK][1] = 0;
        p->v[ATTACK][2] = 0;
        p->v[DECAY][0] = 62;
        p->v[DECAY][1] = 55;
        p->v[DECAY][2] = 50;
        p->v[SUSTAIN][0] = 60;
        p->v[SUSTAIN][1] = 25;
        p->v[SUSTAIN][2] = 75;
        p->v[RELEASE][0] = 45;
        p->v[RELEASE][1] = 40;
        p->v[RELEASE][2] = 45;
        p->g[FILTER_ON] = 1;
        p->g[FILTER_MODEL] = FILTER_LADDER;
        p->g[CUTOFF] = 52;
        p->g[RESONANCE] = 15;
        p->g[DRIVE] = 20;
        p->g[CUT1_SRC] = E1;
        p->g[CUT1_DEPTH] = 30;
        p->g[CUT2_SRC] = VEL;
        p->g[CUT2_DEPTH] = 15;
        p->g[ENV_MODE] = ENV_SNAPPY;
        p->g[PLAY_MODE] = PLAY_MONO;
        p->g[LEGATO] = 1;
        p->g[GLIDE] = 40;
    } else if (slot == 2) {
        /* MIST: stereo Analog pad, K35 animated by LFO1 and X1, alternating
           PD shapes SAW/SQUARE kept from v1. */
        p->v[INDEX][0] = 12;
        p->v[INDEX][2] = 18;
        p->v[PM_SRC][0] = O2;
        p->v[PM_SRC][1] = O3;
        p->v[PM_SRC][2] = O4;
        p->v[PM_SRC][3] = O1;
        p->v[AMOUNT][0] = 43;
        p->v[AMOUNT][2] = 12;
        p->v[PD_SRC][0] = L1;
        p->v[PD_SRC][1] = L2;
        p->v[PD_SRC][2] = E4;
        p->v[PD_SRC][3] = L4;
        p->v[WAVE_A][0] = SAW;
        p->v[WAVE_A][1] = SQUARE;
        p->v[WAVE_A][2] = HALF;
        p->v[WAVE_A][3] = IMPULSE;
        p->v[WAVE_B][0] = SQUARE;
        p->v[WAVE_B][1] = SAME;
        p->v[WAVE_B][2] = SAME;
        p->v[WAVE_B][3] = SAME;
        p->v[DEPTH][0] = 28;
        p->v[DEPTH][2] = 47;
        p->v[MIX][0] = 76;
        p->v[MIX][2] = 32;
        p->v[RATIO][0] = 3;
        p->v[RATIO][1] = 7;
        p->v[RATIO][2] = 3;
        p->v[RATIO][3] = 11;
        p->v[FINE][2] = 4;
        p->v[ATTACK][0] = 55;
        p->v[ATTACK][1] = 1;
        p->v[ATTACK][2] = 59;
        p->v[ATTACK][3] = 1;
        p->v[DECAY][0] = 72;
        p->v[DECAY][1] = 59;
        p->v[DECAY][2] = 68;
        p->v[DECAY][3] = 48;
        p->v[SUSTAIN][0] = 61;
        p->v[SUSTAIN][1] = 15;
        p->v[SUSTAIN][2] = 28;
        p->v[SUSTAIN][3] = 5;
        p->v[RELEASE][0] = 81;
        p->v[RELEASE][1] = 48;
        p->v[RELEASE][2] = 58;
        p->v[RELEASE][3] = 43;
        p->v[RATE][0] = 39;
        p->v[RATE][1] = 54;
        p->v[RATE][2] = 47;
        p->v[RATE][3] = 63;
        p->v[SHAPE][1] = 1;
        p->v[SHAPE][3] = 1;
        p->g[FILTER_ON] = 1;
        p->g[FILTER_MODEL] = FILTER_K35;
        p->g[CUTOFF] = 58;
        p->g[RESONANCE] = 24;
        p->g[DRIVE] = 12;
        p->g[CUT1_SRC] = L1;
        p->g[CUT1_DEPTH] = 22;
        p->g[CUT2_SRC] = X1;
        p->g[CUT2_DEPTH] = 35;
        p->g[ENV_MODE] = ENV_ANALOG;
        p->g[SPREAD] = 80;
    } else {
        /* SINE: neutral single-operator tuning reference, filter off, A4 = 440 Hz. */
        p->v[MIX][0] = 76;
        p->v[RATIO][0] = 3;
        p->v[SUSTAIN][0] = 100;
    }
}

/* ---------------- PRISME 03 P2.1: v4 128-preset model and store protocol (v3 kept for decode/DSP) ----------------
 * Pure model/migration/store state machine over BankStoreIO: this file never calls plat_store_*
 * itself, so unit tests run the exact production protocol against unmodified storage.c on a
 * simulated NOR flash, and app.c supplies plat_store_* in the firmware, simulator and Web.
 * Load/decode paths never write flash; SAVE writes inactive groups first and OBJ_BANK last. */
_Static_assert(OBJ_BANK == 0 && OBJ_PANEL == 1 && OBJ_BLE == 2, "historical store IDs preserved");
_Static_assert(OBJ_GRP0 == 3 && OBJ_GRP15 == 18 && OBJ_NOBJ == 19, "v3/v4 group object IDs 3..18");

uint32_t bank_v4_group_object(uint32_t set, uint32_t g)
{
    return 3u + 8u * (set & 1u) + (g & 7u);
}

static int bank3_gen_ok(uint32_t g)
{
    return g >= 1u && g <= 0xFFFFFFFEu;
}

static int bank3_extcc_valid(const uint8_t extcc[4])
{
    for (int i = 0; i < 4; i++)
        if (extcc[i] > 119u)
            return 0;
    return 1;
}

static int bank3_mdepth_limit(int r)
{
    return r == MSRC_RATIO ? 24 : 100;
}

static int bank3_name_valid(const char name[8])
{
    for (int i = 0; i < 8; i++) {
        unsigned char c = (unsigned char)name[i];
        if (c < 0x20u || c > 0x7Eu)
            return 0;
    }
    return 1;
}

static void bank_set_name8(char name[8], const char *label)
{
    int done = (label == 0);
    for (int i = 0; i < 8; i++) {
        char c = ' ';
        if (!done) {
            char lc = label[i];
            if (lc == '\0')
                done = 1; /* never read label past its NUL terminator */
            else
                c = lc;
        }
        name[i] = (c >= 0x20 && c <= 0x7E) ? c : ' ';
    }
}

void patch_v3_from_v2(PatchV3 *out, const Patch *in, const char *name8)
{
    memcpy(out->v, in->v, sizeof out->v);
    memcpy(out->g, in->g, sizeof out->g);
    memset(out->msrc, 0, sizeof out->msrc);
    memset(out->mdepth, 0, sizeof out->mdepth);
    static const int8_t fx_def[FX_PARAMS] = {20, 25, 50, 0, 50, 40, 50, 0};
    memcpy(out->fx, fx_def, sizeof out->fx);
    bank_set_name8(out->name, name8);
}

void patch_v3_defaults(PatchV3 *out)
{
    Patch q;
    patch_defaults(&q);
    q.v[MIX][0] = 76;
    for (int i = 0; i < 4; i++)
        q.v[RATIO][i] = 3; /* ratio table index 3 = 1.00 */
    q.v[SUSTAIN][0] = 100;
    patch_v3_from_v2(out, &q, "INIT");
}

void factory_v3(PatchV3 *out, int slot)
{
    static const char *const names[4] = {"GLASS", "FLINT", "MIST", "SINE"};
    if (slot >= 0 && slot < 4) {
        Patch f;
        factory(&f, slot);
        patch_v3_from_v2(out, &f, names[slot]);
    } else {
        patch_v3_defaults(out);
    }
}

int patch_v3_valid(const PatchV3 *p)
{
    if (!p)
        return 0;
    Patch v2;
    memcpy(&v2, p, sizeof v2); /* v and g at exact v2 offsets 0..96 */
    if (!patch_valid(&v2))
        return 0;
    for (int r = 0; r < MSRC_ROWS; r++) {
        int lim = bank3_mdepth_limit(r);
        for (int i = 0; i < 4; i++) {
            int s = p->msrc[r][i];
            if (!(s == NONE || (s >= E1 && s <= X4)))
                return 0;
            if (p->mdepth[r][i] < -lim || p->mdepth[r][i] > lim)
                return 0;
        }
    }
    for (int k = 0; k < FX_PARAMS; k++)
        if (p->fx[k] < 0 || p->fx[k] > 100)
            return 0;
    return bank3_name_valid(p->name);
}

static void patch4_neutral_fields(PatchV4 *out)
{
    memset(out->env_vel, 0, sizeof out->env_vel);
    memset(out->env_key, 0, sizeof out->env_key);
    memset(out->lfo_rsrc, 0, sizeof out->lfo_rsrc); /* NONE (OFF) */
    memset(out->lfo_rdepth, 0, sizeof out->lfo_rdepth);
    out->amp_vel = 100;
}

void patch_v4_from_v3(PatchV4 *out, const PatchV3 *in)
{
    memcpy(out, in, sizeof(PatchV3)); /* exact 137-byte v3 prefix, no field renumbered */
    patch4_neutral_fields(out);
}

void patch_v4_from_v2(PatchV4 *out, const Patch *in, const char *name8)
{
    /* Direct fill (no intermediate PatchV3 copy on the boot path). */
    memcpy(out->v, in->v, sizeof out->v);
    memcpy(out->g, in->g, sizeof out->g);
    memset(out->msrc, 0, sizeof out->msrc);
    memset(out->mdepth, 0, sizeof out->mdepth);
    static const int8_t fx_def[FX_PARAMS] = {20, 25, 50, 0, 50, 40, 50, 0};
    memcpy(out->fx, fx_def, sizeof out->fx);
    bank_set_name8(out->name, name8);
    patch4_neutral_fields(out);
}

void patch_v4_defaults(PatchV4 *out)
{
    Patch q;
    patch_defaults(&q);
    q.v[MIX][0] = 76;
    for (int i = 0; i < 4; i++)
        q.v[RATIO][i] = 3; /* ratio table index 3 = 1.00 */
    q.v[SUSTAIN][0] = 100;
    patch_v4_from_v2(out, &q, "INIT");
}

void factory_v4(PatchV4 *out, int slot)
{
    static const char *const names[4] = {"GLASS", "FLINT", "MIST", "SINE"};
    if (slot >= 0 && slot < 4) {
        Patch f;
        factory(&f, slot);
        patch_v4_from_v2(out, &f, names[slot]);
    } else {
        patch_v4_defaults(out);
    }
}

int patch_v4_valid(const PatchV4 *p)
{
    if (!p)
        return 0;
    PatchV3 v3;
    memcpy(&v3, p, sizeof v3); /* exact 137-byte v3 prefix */
    if (!patch_v3_valid(&v3))
        return 0;
    for (int i = 0; i < 4; i++) {
        if (p->env_vel[i] < -100 || p->env_vel[i] > 100)
            return 0;
        if (p->env_key[i] < -100 || p->env_key[i] > 100)
            return 0;
        if (!control_source(p->lfo_rsrc[i])) /* OFF (NONE) or E1..X4, never O1..O4 */
            return 0;
        if (p->lfo_rdepth[i] < -100 || p->lfo_rdepth[i] > 100)
            return 0;
    }
    if (p->amp_vel < 0 || p->amp_vel > 100)
        return 0;
    return 1;
}

static void bank4_group_hdr_fill(GroupObjV4 *g, uint32_t set, uint32_t idx, uint32_t gen)
{
    g->h = (GroupHdr){GROUP_MAGIC_V4, (uint16_t)GROUP_FORMAT_VERSION_V4, (uint16_t)idx, set, gen};
}

static void bank4_group_fill_init(GroupObjV4 *g, uint32_t set, uint32_t idx, uint32_t gen)
{
    bank4_group_hdr_fill(g, set, idx, gen);
    for (int k = 0; k < GROUP_SLOTS; k++)
        patch_v4_defaults(&g->p[k]);
}

static void bank4_fill_factory(BankV4 *b)
{
    /* INIT is identical on 005..128: build it once and copy, never recompute per slot. */
    PatchV4 init_p;
    patch_v4_defaults(&init_p);
    for (uint32_t g = 0; g < BANK_GROUPS; g++) {
        bank4_group_hdr_fill(&b->group[g], 0, g, g + 1u);
        for (int k = 0; k < GROUP_SLOTS; k++) {
            uint32_t slot = g * GROUP_SLOTS + (uint32_t)k;
            if (slot < 4u)
                factory_v4(&b->group[g].p[k], (int)slot);
            else
                memcpy(&b->group[g].p[k], &init_p, sizeof init_p);
        }
        b->group_gen[g] = g + 1u;
        b->flash_gen[0][g] = 0;
        b->flash_gen[1][g] = 0;
    }
    b->active_set = 0;
    b->manifest_gen = 0;
    b->gen_alloc = BANK_GROUPS + 1u;
    b->group_dirty = 0xFFu;
    b->dirty = 0;
    b->migrated = 0;
    b->degraded = 0;
}

static int bank4_group_hdr_valid(const GroupHdr *h, uint32_t magic, uint16_t version,
                                 uint32_t expected_group, uint32_t expected_set)
{
    return h->magic == magic && h->version == version &&
           expected_group < BANK_GROUPS && expected_set < BANK_SETS &&
           h->group == expected_group && h->set == expected_set && bank3_gen_ok(h->gen);
}

static int bank3_group_obj_valid(const GroupObjV3 *g, uint32_t expected_group, uint32_t expected_set)
{
    if (!bank4_group_hdr_valid(&g->h, GROUP_MAGIC_V3, (uint16_t)GROUP_FORMAT_VERSION_V3, expected_group, expected_set))
        return 0;
    for (int k = 0; k < GROUP_SLOTS; k++)
        if (!patch_v3_valid(&g->p[k]))
            return 0;
    return 1;
}

static int bank4_group_obj_valid(const GroupObjV4 *g, uint32_t expected_group, uint32_t expected_set)
{
    if (!bank4_group_hdr_valid(&g->h, GROUP_MAGIC_V4, (uint16_t)GROUP_FORMAT_VERSION_V4, expected_group, expected_set))
        return 0;
    for (int k = 0; k < GROUP_SLOTS; k++)
        if (!patch_v4_valid(&g->p[k]))
            return 0;
    return 1;
}

static int bank4_manifest_fields_valid(uint32_t version, uint32_t expected_version, uint32_t bytes,
                                       uint32_t active_set, uint32_t gen,
                                       const uint8_t extcc[4], const uint32_t group_gen[BANK_GROUPS])
{
    if (version != expected_version || bytes != sizeof(ManifestV4) ||
        active_set >= BANK_SETS || !bank3_gen_ok(gen) || !bank3_extcc_valid(extcc))
        return 0;
    for (int g = 0; g < BANK_GROUPS; g++)
        if (!bank3_gen_ok(group_gen[g]) || group_gen[g] >= gen)
            return 0;
    return 1;
}

static int bank4_manifest_valid(const ManifestV4 *m)
{
    return bank4_manifest_fields_valid(m->version, BANK_VERSION_V4, m->bytes, m->active_set, m->gen,
                                       m->extcc, m->group_gen);
}

int bank_v4_ram_valid(const BankV4 *b)
{
    if (!b || b->active_set >= BANK_SETS || !bank3_extcc_valid(b->extcc))
        return 0;
    for (uint32_t g = 0; g < BANK_GROUPS; g++) {
        const GroupObjV4 *go = &b->group[g];
        if (go->h.magic != GROUP_MAGIC_V4 || go->h.version != GROUP_FORMAT_VERSION_V4 ||
            go->h.group != g || go->h.set != b->active_set ||
            go->h.gen != b->group_gen[g] || !bank3_gen_ok(go->h.gen))
            return 0;
        for (int k = 0; k < GROUP_SLOTS; k++)
            if (!patch_v4_valid(&go->p[k]))
                return 0;
    }
    return 1;
}

static uint32_t bank4_alloc_tag(BankV4 *b)
{
    if (b->gen_alloc < 1u || b->gen_alloc >= 0xFFFFFFFEu) {
        b->gen_alloc = BANK_GROUPS + 1u;
        for (uint32_t g = 0; g < BANK_GROUPS; g++) {
            b->group_gen[g] = g + 1u;
            b->group[g].h.gen = g + 1u;
        }
        for (int s = 0; s < BANK_SETS; s++)
            for (uint32_t g = 0; g < BANK_GROUPS; g++)
                b->flash_gen[s][g] = 0;
    }
    return b->gen_alloc++;
}

void bank_v4_touch_group(BankV4 *b, uint32_t g)
{
    if (b && g < BANK_GROUPS) {
        uint32_t t = bank4_alloc_tag(b);
        b->group_gen[g] = t;
        b->group[g].h.gen = t;
        b->group_dirty |= 1u << g;
        b->dirty = 1;
    }
}

void bank_v4_touch_cc(BankV4 *b)
{
    if (b)
        b->dirty = 1; /* extcc travels in ManifestV4; no group rewrite needed */
}

static void bank4_restore_ram_headers(BankV4 *b)
{
    for (uint32_t k = 0; k < BANK_GROUPS; k++) {
        b->group[k].h.set = b->active_set;
        b->group[k].h.gen = b->group_gen[k];
    }
}

/* v3 -> v4 in RAM only: preserves all 128 v3 patches, CCs and the v3 active_set so the
 * first explicit SAVE writes v4 groups onto 1 - active_set (never the active v3 set).
 * Returns 3 on a valid v3 manifest, 0 if the v3 manifest itself is domain-invalid. */
static int bank4_load_v3_migration(BankV4 *b, const BankStoreIO *io, const ManifestV3 *m3)
{
    if (!bank4_manifest_fields_valid(m3->version, BANK_VERSION_V3, m3->bytes, m3->active_set, m3->gen,
                                     m3->extcc, m3->group_gen))
        return 0;
    const uint32_t aset = m3->active_set;
    PatchV4 init_p; /* computed once, used only if a v3 group is degraded */
    patch_v4_defaults(&init_p);
    b->active_set = (uint8_t)aset;
    b->manifest_gen = 0;
    b->gen_alloc = BANK_GROUPS + 1u;
    b->group_dirty = 0xFFu;
    b->migrated = 1;
    b->degraded = 0;
    memcpy(b->extcc, m3->extcc, 4);
    for (uint32_t g = 0; g < BANK_GROUPS; g++) {
        b->group_gen[g] = g + 1u;
        b->flash_gen[0][g] = 0;
        b->flash_gen[1][g] = 0;
        uint32_t obj = bank_v4_group_object(aset, g);
        GroupObjV3 tmp3; /* main-loop boot stack only, never IRQ */
        int ok = io->size(obj) == (int)sizeof(GroupObjV3) &&
                 io->load(obj, &tmp3, sizeof tmp3) == (int)sizeof tmp3 &&
                 bank3_group_obj_valid(&tmp3, g, aset) && tmp3.h.gen == m3->group_gen[g];
        bank4_group_hdr_fill(&b->group[g], aset, g, g + 1u);
        if (ok) {
            for (int k = 0; k < GROUP_SLOTS; k++)
                patch_v4_from_v3(&b->group[g].p[k], &tmp3.p[k]);
        } else {
            for (int k = 0; k < GROUP_SLOTS; k++)
                memcpy(&b->group[g].p[k], &init_p, sizeof init_p);
            b->degraded = 1;
        }
    }
    b->dirty = b->degraded; /* clean v3 migration: dirty=0 like v1/v2; degraded group lights SAVE */
    return 3;
}

int bank_v4_load_io(BankV4 *b, const BankStoreIO *io)
{
    if (!b || !io || !io->load || !io->size)
        return -1;
    /* No blanket 19 956-byte memset: every field of BankV4 is written explicitly
     * below on each return path (zero padding in BankV4). */
    const uint8_t defcc[4] = BANK_CC_DEFAULT;

    int sz = io->size(OBJ_BANK);
    if (sz == (int)sizeof(ManifestV4)) {
        ManifestV4 m;
        memset(&m, 0, sizeof m);
        if (io->load(OBJ_BANK, &m, sizeof m) == (int)sizeof m) {
            if (m.version == BANK_VERSION_V4) {
                if (bank4_manifest_valid(&m)) {
                    b->active_set = (uint8_t)m.active_set;
                    b->manifest_gen = m.gen;
                    b->gen_alloc = m.gen;
                    b->dirty = 0;
                    b->migrated = 0;
                    b->degraded = 0;
                    b->group_dirty = 0;
                    memcpy(b->extcc, m.extcc, 4);
                    memcpy(b->group_gen, m.group_gen, sizeof m.group_gen);
                    for (uint32_t g = 0; g < BANK_GROUPS; g++) {
                        uint32_t obj = bank_v4_group_object(m.active_set, g);
                        GroupObjV4 tmp; /* main-loop boot stack only, never IRQ */
                        int ok = io->size(obj) == (int)sizeof(GroupObjV4) &&
                                 io->load(obj, &tmp, sizeof tmp) == (int)sizeof tmp &&
                                 bank4_group_obj_valid(&tmp, g, m.active_set) && tmp.h.gen == m.group_gen[g];
                        if (ok) {
                            b->group[g] = tmp;
                            b->flash_gen[m.active_set][g] = tmp.h.gen;
                        } else {
                            uint32_t fresh = bank4_alloc_tag(b);
                            bank4_group_fill_init(&b->group[g], m.active_set, g, fresh);
                            b->group_gen[g] = fresh;
                            b->flash_gen[m.active_set][g] = 0;
                            b->degraded = 1;
                            b->dirty = 1;
                            b->group_dirty |= 1u << g;
                        }
                    }
                    for (uint32_t g = 0; g < BANK_GROUPS; g++)
                        b->flash_gen[1u - m.active_set][g] = 0;
                    return 4;
                }
            } else if (m.version == BANK_VERSION_V3) {
                ManifestV3 m3;
                memcpy(&m3, &m, sizeof m3); /* identical 52-byte manifest field layout */
                int r = bank4_load_v3_migration(b, io, &m3);
                if (r == 3)
                    return r;
            }
        }
    } else if (sz == (int)sizeof(Bank) || sz == (int)sizeof(BankV1)) {
        uint8_t raw[sizeof(Bank)];
        Bank v2;
        memset(&v2, 0, sizeof v2);
        if (io->load(OBJ_BANK, raw, sizeof raw) == sz) {
            int kind = bank_decode(&v2, raw, (uint32_t)sz);
            if (kind == 1 || kind == 2) {
                static const char *const names[4] = {"GLASS", "FLINT", "MIST", "SINE"};
                PatchV4 init_p;
                patch_v4_defaults(&init_p); /* once: slots 4..127 only (no INIT-then-overwrite on 0..3) */
                for (uint32_t g = 0; g < BANK_GROUPS; g++) {
                    bank4_group_hdr_fill(&b->group[g], 0, g, g + 1u);
                    for (int k = 0; k < GROUP_SLOTS; k++) {
                        uint32_t slot = g * GROUP_SLOTS + (uint32_t)k;
                        if (slot < 4u)
                            patch_v4_from_v2(&b->group[g].p[k], &v2.slot[slot], names[slot]);
                        else
                            memcpy(&b->group[g].p[k], &init_p, sizeof init_p);
                    }
                    b->group_gen[g] = g + 1u;
                    b->flash_gen[0][g] = 0;
                    b->flash_gen[1][g] = 0;
                }
                memcpy(b->extcc, v2.extcc, 4);
                if (!bank3_extcc_valid(b->extcc))
                    memcpy(b->extcc, defcc, 4);
                b->active_set = 0;
                b->manifest_gen = 0;
                b->gen_alloc = BANK_GROUPS + 1u;
                b->migrated = 1;
                b->dirty = 0;
                b->degraded = 0;
                b->group_dirty = 0xFFu;
                return kind;
            }
        }
    }

    /* Empty, unreadable, wrong-size or domain-invalid: defaults in RAM, zero flash writes. */
    bank4_fill_factory(b);
    memcpy(b->extcc, defcc, 4);
    return 0;
}

int bank_v4_save_io(BankV4 *b, const BankStoreIO *io)
{
    if (!b || !io || !io->save)
        return -3;
    if (!b->dirty && !b->migrated)
        return 0;
    if (!bank_v4_ram_valid(b) || !bank3_extcc_valid(b->extcc))
        return -3;

    uint32_t target = 1u - b->active_set;
    int need_reseed = (b->gen_alloc < 1u || b->gen_alloc >= 0xFFFFFFFEu);
    for (uint32_t g = 0; !need_reseed && g < BANK_GROUPS; g++)
        if (!bank3_gen_ok(b->group_gen[g]) || b->group_gen[g] >= b->gen_alloc)
            need_reseed = 1;
    if (need_reseed) {
        b->gen_alloc = BANK_GROUPS + 1u;
        for (uint32_t k = 0; k < BANK_GROUPS; k++) {
            b->group_gen[k] = k + 1u;
            b->group[k].h.gen = k + 1u;
            b->group_dirty |= 1u << k;
        }
        for (int st = 0; st < BANK_SETS; st++)
            for (uint32_t k = 0; k < BANK_GROUPS; k++)
                b->flash_gen[st][k] = 0;
    }
    uint32_t manifest_watermark = b->gen_alloc;

    for (uint32_t g = 0; g < BANK_GROUPS; g++) {
        int dirty_g = ((b->group_dirty & (1u << g)) != 0) || b->migrated ||
                      b->flash_gen[target][g] == 0 || b->flash_gen[target][g] != b->group_gen[g];
        if (!dirty_g)
            continue;
        b->group[g].h = (GroupHdr){GROUP_MAGIC_V4, (uint16_t)GROUP_FORMAT_VERSION_V4, (uint16_t)g, target, b->group_gen[g]};
        uint32_t obj = bank_v4_group_object(target, g);
        if (io->save(obj, &b->group[g], sizeof(GroupObjV4)) != 0) {
            bank4_restore_ram_headers(b);
            return -1;
        }
        b->flash_gen[target][g] = b->group_gen[g];
    }

    ManifestV4 m;
    memset(&m, 0, sizeof m);
    m.version = BANK_VERSION_V4;
    m.bytes = sizeof(ManifestV4);
    m.active_set = target;
    m.gen = manifest_watermark;
    memcpy(m.extcc, b->extcc, 4);
    memcpy(m.group_gen, b->group_gen, sizeof m.group_gen);
    if (!bank4_manifest_valid(&m)) {
        bank4_restore_ram_headers(b);
        return -3;
    }
    if (io->save(OBJ_BANK, &m, sizeof m) != 0) {
        bank4_restore_ram_headers(b);
        return -2;
    }

    b->active_set = (uint8_t)target;
    b->manifest_gen = manifest_watermark;
    for (uint32_t k = 0; k < BANK_GROUPS; k++) {
        b->group[k].h.set = target;
        b->group[k].h.gen = b->group_gen[k];
    }
    b->group_dirty = 0;
    b->dirty = 0;
    b->migrated = 0;
    b->degraded = 0;
    return 1;
}

int duration_ms(int x)
{
    return 2 + (int)(fm_exp2f(0.13f * x) - 0.5f);
}
int rate_centi(int x)
{
    return (int)(5.0f * fm_exp2f(0.0964f * x) + 0.5f);
}
/* Mode-specific ADSR durations, shared by the engine and the future UI.
 * Normal keeps duration_ms exactly. Snappy halves the attack and scales
 * decay and release by 0.65. Analog rounds the attack and stretches decay
 * and release by 1.25. Whole milliseconds are rounded half up and floored
 * at 1 ms (more than one control tick at 44.1 kHz). */
int env_time_ms(int mode, int stage, int x)
{
    int d = duration_ms(x);
    int ms = d;
    if (mode == ENV_SNAPPY) {
        if (stage == ENV_STAGE_ATTACK)
            ms = (d + 1) / 2;
        else
            ms = (d * 65 + 50) / 100;
    } else if (mode == ENV_ANALOG) {
        if (stage == ENV_STAGE_ATTACK)
            ms = d;
        else
            ms = (d * 125 + 50) / 100;
    }
    return ms < 1 ? 1 : ms;
}
/* Glide Off..2 s: exponential feel, exact 0 at Off and 2000 ms at 100. */
int glide_ms(int x)
{
    if (x <= 0)
        return 0;
    if (x >= 100)
        return 2000;
    float v = 1.f + 1999.f * (fm_exp2f(0.11f * x) - 1.f) * (1.f / 2047.f);
    int ms = (int)(v + .5f);
    if (ms < 1)
        ms = 1;
    else if (ms > 2000)
        ms = 2000;
    return ms;
}

#define INLINE static inline __attribute__((always_inline))
static float cosine[1025], bend[5][257];
INLINE float unit(float x)
{
    return x < 0 ? 0 : x > 1 ? 1 : x;
}
/* Analog decay/release: normalised 2^(-4u) reaching zero exactly at u = 1.
 * The exponential is bounded, monotonic and needs no libm. */
#define ENV_ANALOG_K 4.f
#define ENV_ANALOG_END 0.0625f
/* Normalised stage curve: attack rises 0 -> 1, decay and release fall 1 -> 0.
 * Snappy decay is curved (1-u)^2, Analog attack is rounded 1-(1-u)^2 and its
 * decay/release are exponential with a deterministic end. */
float env_curve(int mode, int stage, float u)
{
    if (u <= 0.f)
        u = 0.f;
    else if (u >= 1.f)
        u = 1.f;
    if (mode == ENV_SNAPPY) {
        if (stage == ENV_STAGE_ATTACK)
            return u;
        if (stage == ENV_STAGE_DECAY) {
            float r = 1.f - u;
            return r * r;
        }
        return 1.f - u;
    }
    if (mode == ENV_ANALOG) {
        if (stage == ENV_STAGE_ATTACK) {
            float r = 1.f - u;
            return 1.f - r * r;
        }
        if (u <= 0.f)
            return 1.f;
        if (u >= 1.f)
            return 0.f;
        return (fm_exp2f(-ENV_ANALOG_K * u) - ENV_ANALOG_END) *
               (1.f / (1.f - ENV_ANALOG_END));
    }
    return stage == ENV_STAGE_ATTACK ? u : 1.f - u;
}
INLINE float lookup(const float *tab, float x)
{
    int i = (int)x;
    return tab[i] + (x - i) * (tab[i + 1] - tab[i]);
}
INLINE float wave(float t)
{
    /* t in [-1.6, 2.6]. Wrap AFTER PM, never in the oscillator state. */
    t += 2;
    return lookup(cosine, (t - (int)t) * 1024);
}
INLINE float warp(int shape, float t, float d)
{
    return t + d * lookup(bend[shape], t * 256);
}
static float slow_wave(int w, float t)
{
    if (w == 1)
        return 1 - 4 * fm_fabsf(t - 0.5f);
    if (w == 2)
        return 2 * t - 1;
    if (w == 3)
        return t < 0.5f ? 1 : -1;
    return wave(t - 0.25f);
}
/* Control source normalisation shared by PM Mod now and Cutoff Mod in the
   filter lot. E1..E4, VEL and X1..X4 are unipolar [0, 1]. L1..L4 are bipolar
   [-1, +1]. KEY is the played note centred on MIDI 60, (note - 60) / 48:
   four octaves (48 semitones) give +/-1, so a 100 % cutoff depth follows
   exactly one octave per octave around C4. KEY is kept per voice as a
   semitone offset and never follows bend or operator ratio; it is clipped
   here to keep modulation bounded.
   PM Mod multiplies the PM index by a factor with depth in [-1, +1], OFF
   giving 1 (current PM). Unipolar sources interpolate continuously between
   depth -1 -> 1 - source, depth 0 -> 1 and depth +1 -> source:
     depth >= 0: 1 - depth * (1 - source)
     depth <= 0: 1 + depth * source
   so +100 % VEL fades PM with velocity and -100 % gives more PM at low
   velocity and less at high velocity. Bipolar sources keep the signed,
   bounded law 1 - |depth| + depth * source -> source at +100 %, -source
   at -100 %, always in [-1, +1], depth 0 giving 1. */
INLINE float key_norm(float semitones)
{
    return fm_clampf(semitones * (1.f / 48.f), -1.f, 1.f);
}
INLINE int control_bipolar(int src)
{
    return (src >= L1 && src <= L4) || src == KEY;
}
INLINE float pm_mod_factor(int src, float depth, float source)
{
    if (src == NONE)
        return 1.f;
    if (control_bipolar(src))
        return 1.f - fm_fabsf(depth) + depth * source;
    return 1.f + depth * (depth >= 0.f ? source - 1.f : source);
}
/* P2.2 unipolar playing response: +100 % interpolates 1 -> v, -100 %
 * interpolates 1 -> 1-v. Endpoint branches also keep legacy PCM bit-exact. */
INLINE float response_gain(float sensitivity, float v)
{
    v = fm_clampf(v, 0.f, 1.f);
    if (sensitivity >= 1.f)
        return v;
    if (sensitivity <= -1.f)
        return 1.f - v;
    if (sensitivity > 0.f)
        return 1.f + sensitivity * (v - 1.f);
    if (sensitivity < 0.f)
        return 1.f + sensitivity * v;
    return 1.f;
}
/* Duration multiplier for A/D/R. Voice.key is already bounded to +/-96
 * semitones; the explicit +/-8 octave clamp keeps every step finite. */
static float response_key_scale(float key, float sensitivity)
{
    if (key == 0.f || sensitivity == 0.f)
        return 1.f;
    float octaves = -(key * (1.f / 12.f)) * sensitivity;
    octaves = fm_clampf(octaves, -8.f, 8.f);
    return fm_exp2f(octaves);
}
/* P2.3 Rate depth is normalized to +/-1 = +/-4 octaves. Source values keep
 * their existing route normalization (E/VEL/X unipolar, LFO/KEY bipolar). */
INLINE float lfo_rate_multiplier(float depth, float source)
{
    /* Validated depth and route sources already bound the exponent to +/-4. */
    return fm_exp2f(depth * 4.f * source);
}
INLINE float lfo_rate_increment(float base, float depth, float source)
{
    /* A single phase wrap per control tick remains sufficient and bounded. */
    return fm_clampf(base * lfo_rate_multiplier(depth, source), .000001f, .45f);
}
static float frac_part(float x)
{
    return x - fm_floorf(x);
}
/* Illustrative source value for the editor graph: never indexes by source
   number without bounds, unlike the v1 assumption that everything after L1
   was an LFO. Unipolar sources are shown full scale, KEY at centre. */
static float preview_source(const Patch *p, int i, int src, float t)
{
    if (src >= O1 && src <= O4) {
        int k = src - O1;
        int ri = p->v[RATIO][i], rk = p->v[RATIO][k];
        if (ri < 0 || ri > 18)
            ri = 0;
        if (rk < 0 || rk > 18)
            rk = 0;
        float u = t * ratios[rk] / ratios[ri];
        return wave(frac_part(u));
    }
    if (src >= E1 && src <= E4)
        return 1;
    if (src >= L1 && src <= L4)
        return slow_wave(p->v[SHAPE][src - L1], frac_part(t));
    if (src == VEL || (src >= X1 && src <= X4))
        return 1;
    return 0;
}
static void make_tables(void)
{
    filter_tables_init();
    for (int j = 0; j <= 1024; j++)
        cosine[j] = fm_cosf(j * (FM_TWO_PI / 1024));
    for (int j = 0; j <= 256; j++) {
        float t = j / 256.f;
        /* Store displacement from the unwarped phase. Both endpoints are zero. */
        bend[SAW][j] = (t < 0.0625f ? 8 * t : 0.5f + (t - 0.0625f) * (8.f / 15)) - t;
        bend[SQUARE][j] = 0.5f * (unit(8 * t - 1.5f) + unit(8 * t - 5.5f)) - t;
        bend[IMPULSE][j] = unit(5 * t - 2) - t;
        bend[DOUBLE][j] = unit(6 * t - 1) + unit(6 * t - 4) - unit(8 * t - 3.5f) - t;
        bend[HALF][j] = unit(2 * t) - t;
    }
}
float preview(const Patch *p, int i, float t, int lfo)
{
    if (lfo)
        return slow_wave(p->v[SHAPE][i], frac_part(t));
    int w = p->v[(int)fm_floorf(t) & 1 ? WAVE_B : WAVE_A][i];
    if (w == SAME)
        w = p->v[WAVE_A][i];
    if (w < SAW || w > HALF)
        w = SAW;
    float mod[2] = {0};
    for (int j = 0; j < 2; j++)
        mod[j] = preview_source(p, i, p->v[j ? PM_SRC : PD_SRC][i], t);
    float d = unit((p->v[AMOUNT][i] + p->v[DEPTH][i] * mod[0]) * .01f);
    float m = fm_clampf(.01f * p->v[INDEX][i], -1.f, 1.f);
    int msrc = p->v[PM_MOD_SRC][i], mdepth = p->v[PM_MOD][i];
    if (mdepth < -100)
        mdepth = -100;
    else if (mdepth > 100)
        mdepth = 100;
    float pm = 1.5f * m * fm_fabsf(m) * mod[1];
    if (msrc >= E1 && msrc <= X4 && mdepth != 0)
        pm *= pm_mod_factor(msrc, mdepth * .01f, preview_source(p, i, msrc, t));
    return wave(warp(w, frac_part(t), d) + pm);
}

typedef struct {
    float pitch, mix, base, pd, pm, rate, a, d, s, r;
    float pm_mod, bend_oct;
    int pdsrc, pmsrc, pm_modsrc, wa, wb, shape, reset, emode;
} Settings;
typedef struct {
    float mix, base, pd, pm;
} Gains;
typedef struct {
    float phase, inc, env, release, lfo, last, guard;
    float epos, estart; /* curved envelope stage progress and start level */
    int stage, parity, shape, emode;
} Osc;
typedef struct {
    Osc op[4];
    float hz, velocity, last, tail, history[4];
    float key; /* played note transposed, in semitones from MIDI 60: no bend */
    Filter filter;
    uint32_t age;
    uint16_t tail_ticks;
    int id, active, held;
    float level; /* recent estimated output level for Quietest stealing */
    float pan, panl, panr, pan_dl, pan_dr; /* smooth per-voice balance */
    float pitch, pitch_from, pitch_target; /* semitones (MIDI note) */
    float glide_pos, glide_len; /* elapsed and total glide control ticks */
    int slot, gliding;
    /* Lot 12 v3 per-voice modulation route smoothing state (Ratio, Fine, Level per
     * operator). Lives in Voice so CPU1's work copies advance routes privately
     * and never race with CPU0. rsrc NONE + rcur 0 means exact v2 neutral. */
    int rsrc[3][4];
    float rcur[3][4];
    float mout[4]; /* per-voice mix gain at tick end when Level route active */
} Voice;
enum { MONO_MAX = 32 };
typedef struct {
    int id, midi, velocity;
} MonoNote;
/* P2.2 per-voice playing response. Kept outside Voice so all pre-P2.2 Engine
 * offsets remain stable; CPU2 saves/restores it alongside the worker Voices. */
typedef struct {
    float env_gain[4], env_target[4];
    float key_scale[4], key_target[4];
    float env_out[4]; /* scaled envelope endpoint shared by operators and every E route */
    float amp_gain, amp_end, amp_target, amp_step;
} Response;
/* P2.3 per-voice LFO Rate path. mix=0 is the exact legacy output, mix=1 the
 * modulated output; intermediate values crossfade without a phase/rate jump. */
typedef struct {
    float phase[4], rate[4], mix[4];
    uint8_t active[4], reset[4];
} LfoRate;
/* Exact multiplier cache: reused only for bit-identical (source, depth). */
typedef struct {
    float multiplier[4], exponent[4];
} LfoCache;
typedef struct {
    Settings target[4];
    Gains gain[4];
    int pdsrc[4], pmsrc[4], pmmodsrc[4];
    float pmmod[4], freephase[4], speed[4], master, dc, old;
    float dc_r, old_r; /* right channel DC blocker (left keeps dc/old) */
    float x[4]; /* smoothed X1..X4 source values, 0..1 */
    float bend, bend_target;
    uint8_t ccmap[4], ccraw[120];
    /* Filter target and current smoothed state. */
    uint8_t f_on_t, f_model_t;
    float f_cutoff_t, f_res_t, f_drive_t;
    int f_tsrc[4];
    float f_tdepth[4];
    float f_cutoff, f_res, f_drive;
    int f_src[4];
    float f_depth[4];
    float spread_t;
    int play_mode, play_mode_t, steal_mode, legato, glide;
    int mono_voice, mono_count;
    int poly_turn, phrase_order; /* alternating L/R preference for detached poly phrases */
    MonoNote mono[MONO_MAX];
    uint32_t age;
    Voice v[VOICES];
    /* Lot 12 v3 route targets (source id, signed raw depth in ST / ct / %). Appended
     * after v[] so every pre-existing Engine offset read by benches is unchanged. */
    int rt_tsrc[MSRC_ROWS][4];
    int rt_tdepth[MSRC_ROWS][4];
    /* P2.2 targets and per-voice response, appended after all benchmarked fields. */
    float env_vel_t[4], env_key_t[4], amp_vel_t;
    Response resp[VOICES];
    /* P2.3 LFO Rate targets and per-voice transition state, appended last. */
    int lfo_rsrc_t[4];
    float lfo_rdepth_t[4];
    LfoRate lfo_rate[VOICES];
    LfoCache lfo_cache[VOICES];
} Engine;
static Engine syn;
/* Lots 13.1/13.2: one CPU0 stereo Chorus A then Plate C after the voice sum.
 * Complete states, delay lines and chunked Plate scratch stay out of .bss. */
static FxChorusDouble chorus PLAT_POOL;
static FxReverbPlateHalf plate PLAT_POOL;
_Static_assert(FS == 44100 && TICK == PLATE_CHUNK,
               "FX use the fixed 44.1 kHz device clock and 32-frame chunks");
_Static_assert(offsetof(Engine, pmmodsrc) == 416 && offsetof(Engine, pmmod) == 432 &&
               offsetof(Engine, x) == 500 && offsetof(Engine, bend) == 516 &&
               offsetof(Engine, f_tsrc) == 664 && offsetof(Engine, f_tdepth) == 680 &&
               offsetof(Engine, f_cutoff) == 696 && offsetof(Engine, f_src) == 708 &&
               offsetof(Engine, f_depth) == 724 && offsetof(Engine, spread_t) == 740 &&
               offsetof(Engine, play_mode) == 744 && offsetof(Engine, f_model_t) == 649 &&
               offsetof(Engine, rt_tsrc) == 3264 && offsetof(Engine, rt_tdepth) == 3312,
               "benchmark Engine offsets unchanged");
_Static_assert(sizeof(Response) == 96 && offsetof(Engine, env_vel_t) == 3360 &&
               offsetof(Engine, env_key_t) == 3376 && offsetof(Engine, amp_vel_t) == 3392 &&
               offsetof(Engine, resp) == 3396,
               "P2.2 response appended without moving pre-P2.2 Engine fields");
_Static_assert(sizeof(LfoRate) == 56 && sizeof(LfoCache) == 32 &&
               offsetof(Engine, lfo_rsrc_t) == 3780 && offsetof(Engine, lfo_rdepth_t) == 3796 &&
               offsetof(Engine, lfo_rate) == 3812 && offsetof(Engine, lfo_cache) == 4036 &&
               sizeof(Engine) == 4164,
               "P2.3 LFO Rate and exact cache appended without moving earlier fields");
_Static_assert(MSRC_ROWS == 3 && offsetof(PatchV3, msrc) == 97 && offsetof(PatchV3, mdepth) == 109 &&
               offsetof(PatchV3, fx) == 121, "PatchV3 format v3 unchanged");
#ifdef PLAT_HOST
static float host_dry[TICK];   /* test hook: last voice mix immediately before its filter */
static float host_bus[TICK];   /* test hook: dry post-pan bus, before Chorus A */
static float host_bus_r[TICK];
static float host_fx[TICK];    /* test hook: post-Chorus bus, before Plate */
static float host_fx_r[TICK];
static float host_plate[TICK]; /* test hook: post-Plate, before DC/master/protection */
static float host_plate_r[TICK];
static float host_pre[TICK];   /* test hook: after DC/master, before soft knee */
static float host_pre_r[TICK];
#endif

static void response_retarget(Voice *v)
{
    Response *r = &syn.resp[v->slot];
    for (int i = 0; i < 4; i++) {
        r->env_target[i] = response_gain(syn.env_vel_t[i], v->velocity);
        r->key_target[i] = response_key_scale(v->key, syn.env_key_t[i]);
    }
    r->amp_target = response_gain(syn.amp_vel_t, v->velocity);
}
static void response_retarget_all(void)
{
    for (int i = 0; i < VOICES; i++)
        if (syn.v[i].active)
            response_retarget(&syn.v[i]);
}
static void response_snap(Voice *v)
{
    Response *r = &syn.resp[v->slot];
    response_retarget(v);
    for (int i = 0; i < 4; i++) {
        r->env_gain[i] = r->env_target[i];
        r->key_scale[i] = r->key_target[i];
        r->env_out[i] = 0.f;
    }
    r->amp_gain = r->amp_end = r->amp_target;
    r->amp_step = 0.f;
}
static void lfo_rate_snap(Voice *v)
{
    LfoRate *r = &syn.lfo_rate[v->slot];
    LfoCache *c = &syn.lfo_cache[v->slot];
    for (int i = 0; i < 4; i++) {
        int active = syn.lfo_rsrc_t[i] != NONE && syn.lfo_rdepth_t[i] != 0.f;
        r->rate[i] = syn.speed[i];
        r->active[i] = (uint8_t)active;
        r->reset[i] = (uint8_t)syn.target[i].reset;
        r->mix[i] = active ? 1.f : 0.f;
        /* At note-on, modulated FREE starts at the common phase and modulated
         * RESET at zero. OFF keeps the legacy path bit-exact. */
        r->phase[i] = active ? (syn.target[i].reset ? 0.f : syn.freephase[i]) : 0.f;
        c->multiplier[i] = 1.f;
        c->exponent[i] = 9.f; /* outside +/-4: force first evaluation */
    }
}
static float cached_lfo_increment(float base, LfoCache *c, int i, float exponent)
{
    float multiplier;
    if (c->exponent[i] == exponent) {
        multiplier = c->multiplier[i];
    } else {
        multiplier = fm_exp2f(exponent);
        c->multiplier[i] = multiplier;
        c->exponent[i] = exponent;
    }
    return fm_clampf(base * multiplier, .000001f, .45f);
}

enum { RISE, FALL, HOLD };
_Static_assert(APP_BLOCK % TICK == 0, "Whole control intervals required");
_Static_assert(VOICES == 4, "Review worker partition and voice order");
/* Per-tick stage progress for one control interval, floored at one tick. */
INLINE float env_step(int ms)
{
    if (ms < 1)
        ms = 1;
    return (TICK * 1000.f / FS) / (float)ms;
}
/* Fixed voice-slot positions: the allocation order {0, 2, 1, 3} puts the
 * first two notes hard left/right and the next two at symmetric inner
 * positions. Slots never move during a note, so the image is stable. */
static const float voice_pan[VOICES] = {-1.f, -1.f / 3.f, 1.f, 1.f / 3.f};
INLINE void pan_gains(float pan, float *l, float *r)
{
    if (pan < -1.f)
        pan = -1.f;
    else if (pan > 1.f)
        pan = 1.f;
    *l = pan > 0.f ? 1.f - pan : 1.f;
    *r = pan < 0.f ? 1.f + pan : 1.f;
}

/* Legacy v2 has no FX fields: retain its exact neutral render. Initialisation
 * clears both delay histories; a live patch change only moves smoothed targets. */
static void chorus_legacy(int init)
{
    if (init)
        fx_chorus_double_init(&chorus, .20f, .25f, .50f, 0.f);
    else
        fx_chorus_double_set(&chorus, .20f, .25f, .50f, 0.f);
}

static void chorus_v3(const PatchV3 *p, int init)
{
    /* Division gives the same correctly-rounded normalised values as the 13A
     * listening settings (30/100 -> .30f, 85/100 -> .85f), unlike x*.01f. */
    float rate = p->fx[FX_CH_RATE] / 100.f;
    float depth = p->fx[FX_CH_DEPTH] / 100.f;
    float width = p->fx[FX_CH_WIDTH] / 100.f;
    float mix = p->fx[FX_CH_MIX] / 100.f;
    if (init)
        fx_chorus_double_init(&chorus, rate, depth, width, mix);
    else
        fx_chorus_double_set(&chorus, rate, depth, width, mix);
}

static void plate_legacy(int init)
{
    if (init)
        fx_reverb_plate_half_init(&plate, .50f, .40f, .50f, 0.f);
    else
        fx_reverb_plate_half_set(&plate, .50f, .40f, .50f, 0.f);
}

static void plate_v3(const PatchV3 *p, int init)
{
    float size = p->fx[FX_PL_SIZE] / 100.f;
    float decay = p->fx[FX_PL_DECAY] / 100.f;
    float tone = p->fx[FX_PL_TONE] / 100.f;
    float mix = p->fx[FX_PL_MIX] / 100.f;
    if (init)
        fx_reverb_plate_half_init(&plate, size, decay, tone, mix);
    else
        fx_reverb_plate_half_set(&plate, size, decay, tone, mix);
}

#if PRISME_BENCH_CASCADE
/* Isolated strict-stress builds only: avoid Gray-code UI acceleration while
 * proving the real route and cascade DSP paths. Normal firmware never sees this. */
static void bench_cascade(int init)
{
    static const int src[MSRC_ROWS] = {L1, L2, L4};
    static const int depth[MSRC_ROWS] = {12, -25, 25};
    for (int r = 0; r < MSRC_ROWS; r++)
        for (int i = 0; i < 4; i++) {
            syn.rt_tsrc[r][i] = i == r ? src[r] : NONE;
            syn.rt_tdepth[r][i] = i == r ? depth[r] : 0;
        }
    if (init) {
        /* chorus_v3/plate_v3 just cleared the histories. Set the standard
         * listening targets directly instead of clearing them a second time. */
        chorus.tr = .30f; chorus.td = .55f; chorus.tw = .85f; chorus.tm = .35f;
        chorus.rate = chorus.tr; chorus.depth = chorus.td;
        chorus.width = chorus.tw; chorus.mix = chorus.tm;
        plate.mix = plate.tmix = .30f;
        plate.core.tsize = plate.core.size = .55f;
        plate.core.tdecay = plate.core.decay = .65f;
        plate.core.ttone = plate.core.tone = .65f;
        float g = 0.30f + 0.655f * plate.core.decay;
        plate.core.a_tone = plate22_tone_coeff(plate.core.tone);
        plate.core.wet_norm = fx_sqrtf(1.f - g * g);
        plate.core.lfo1 = 0.f;
        plate.core.lfo2 = .37f;
    } else {
        fx_chorus_double_set(&chorus, .30f, .55f, .85f, .35f);
        fx_reverb_plate_half_set(&plate, .55f, .65f, .65f, .30f);
    }
}
#endif

static void apply_play_mode(void);

void engine_set(const Patch *p)
{
    int bend_range = clamp(p->g[BEND_RANGE], 0, 48);
    int bend_targets = p->g[BEND_TARGETS] & 15;
    int emode = clamp(p->g[ENV_MODE], ENV_NORMAL, ENV_ANALOG);
    syn.play_mode_t = p->g[PLAY_MODE] == PLAY_MONO ? PLAY_MONO : PLAY_POLY;
    syn.steal_mode = p->g[STEAL_MODE] == STEAL_QUIETEST ? STEAL_QUIETEST : STEAL_OLDEST;
    syn.legato = p->g[LEGATO] != 0;
    syn.glide = clamp(p->g[GLIDE], 0, 100);
    syn.spread_t = clamp(p->g[SPREAD], 0, 100) * .01f;
    syn.amp_vel_t = 1.f; /* legacy/v3 has the original fixed velocity mix */
    for (int i = 0; i < 4; i++) {
        syn.env_vel_t[i] = syn.env_key_t[i] = 0.f;
        syn.lfo_rsrc_t[i] = NONE;
        syn.lfo_rdepth_t[i] = 0.f;
        Settings *s = &syn.target[i];
        int r = p->v[RATIO][i];
        if (r < 0 || r > 18)
            r = 0;
        s->pitch = .01f * ratios[r] * fm_exp2f(p->v[FINE][i] / 1200.f);
        s->mix = .01f * p->v[MIX][i];
        s->base = .01f * p->v[AMOUNT][i];
        s->pd = .01f * p->v[DEPTH][i];
        float m = .01f * p->v[INDEX][i];
        s->pm = 1.5f * m * fm_fabsf(m);
        int pmsrc = p->v[PM_SRC][i];
        if (pmsrc < NONE || pmsrc >= SOURCES)
            pmsrc = NONE;
        int pdsrc = p->v[PD_SRC][i];
        if (pdsrc < NONE || pdsrc > L4)
            pdsrc = NONE;
        int pm_modsrc = p->v[PM_MOD_SRC][i];
        if (!control_source(pm_modsrc))
            pm_modsrc = NONE;
        int pm_mod = p->v[PM_MOD][i];
        if (pm_mod < -100)
            pm_mod = -100;
        else if (pm_mod > 100)
            pm_mod = 100;
        s->pmsrc = pmsrc;
        s->pdsrc = pdsrc;
        s->pm_modsrc = pm_modsrc;
        s->pm_mod = .01f * pm_mod;
        s->bend_oct = (bend_targets & (1 << i)) ? bend_range * (1.f / 12.f) : 0;
        s->wa = p->v[WAVE_A][i];
        if (s->wa < SAW || s->wa > HALF)
            s->wa = SAW;
        s->wb = p->v[WAVE_B][i];
        if (s->wb < SAW || s->wb > SAME)
            s->wb = SAW;
        if (s->wb == SAME)
            s->wb = s->wa;
        s->emode = emode;
        /* Normal keeps the exact v1 expression and values. */
        s->a = env_step(env_time_ms(emode, ENV_STAGE_ATTACK, p->v[ATTACK][i]));
        s->d = env_step(env_time_ms(emode, ENV_STAGE_DECAY, p->v[DECAY][i]));
        s->s = .01f * p->v[SUSTAIN][i];
        s->r = env_step(env_time_ms(emode, ENV_STAGE_RELEASE, p->v[RELEASE][i]));
        s->rate = rate_centi(p->v[RATE][i]) * (.01f * TICK / FS);
        s->shape = p->v[SHAPE][i];
        s->reset = p->v[RESET][i];
    }
    int fcut = clamp(p->g[CUTOFF], 0, 100);
    int fres = clamp(p->g[RESONANCE], 0, 100);
    int fdrive = clamp(p->g[DRIVE], 0, 100);
    syn.f_on_t = p->g[FILTER_ON] != 0;
    syn.f_model_t = p->g[FILTER_MODEL] == FILTER_LADDER ? FILTER_LADDER : FILTER_K35;
    syn.f_cutoff_t = fcut * .01f;
    syn.f_res_t = fres * .01f;
    syn.f_drive_t = fdrive * .01f;
    for (int i = 0; i < 4; i++) {
        int src = p->g[CUT1_SRC + i];
        if (!control_source(src))
            src = NONE;
        int depth = clamp(p->g[CUT1_DEPTH + i], -100, 100);
        syn.f_tsrc[i] = src;
        syn.f_tdepth[i] = depth * .01f;
    }
    /* Legacy v2 entry point has no v3 routes: neutral OFF targets. */
    for (int r = 0; r < MSRC_ROWS; r++)
        for (int i = 0; i < 4; i++) {
            syn.rt_tsrc[r][i] = NONE;
            syn.rt_tdepth[r][i] = 0;
        }
#if PRISME_BENCH_FILTER
    /* Isolated benchmark builds only (tools/bench_filters.py). Normal builds
     * keep the patch's filter state; factory presets leave it off. */
#ifndef PRISME_BENCH_CUTOFF
#define PRISME_BENCH_CUTOFF 55
#endif
#ifndef PRISME_BENCH_RES
#define PRISME_BENCH_RES 50
#endif
#ifndef PRISME_BENCH_DRIVE
#define PRISME_BENCH_DRIVE 50
#endif
    syn.f_on_t = 1;
    syn.f_model_t = PRISME_BENCH_FILTER == 2 ? FILTER_LADDER : FILTER_K35;
    syn.f_cutoff_t = PRISME_BENCH_CUTOFF * .01f;
    syn.f_res_t = PRISME_BENCH_RES * .01f;
    syn.f_drive_t = PRISME_BENCH_DRIVE * .01f;
    /* Every cutoff link is active: two free LFOs, the X1 controller (fed by
       MIDI CC) and per-voice KEY tracking, all with non-zero signed depths. */
    static const int bench_fsrc[4] = {L1, L2, X1, KEY};
    static const float bench_fdepth[4] = {.35f, -.30f, .45f, .60f};
    for (int i = 0; i < 4; i++) {
        syn.f_tsrc[i] = bench_fsrc[i];
        syn.f_tdepth[i] = bench_fdepth[i];
        /* PM Mod on all four operators, scaled by velocity (varied per note). */
        syn.target[i].pm_modsrc = VEL;
        syn.target[i].pm_mod = .75f;
    }
#endif
    chorus_legacy(0);
    plate_legacy(0);
    response_retarget_all();
    apply_play_mode();
}
void engine_stop(void)
{
    for (int i = 0; i < VOICES; i++)
        syn.v[i].active = 0;
    syn.mono_count = 0;
    syn.mono_voice = 0;
    syn.poly_turn = 0;
    syn.phrase_order = 0;
    syn.play_mode = syn.play_mode_t;
    syn.old = syn.dc = syn.old_r = syn.dc_r = 0;
    /* Lot 13.3: panic includes FX tails. Clear both histories but preserve the
     * current preset's targets, so new notes never retrieve the old sound. */
    fx_chorus_double_init(&chorus, chorus.tr, chorus.td, chorus.tw, chorus.tm);
    fx_reverb_plate_half_init(&plate, plate.core.tsize, plate.core.tdecay,
                              plate.core.ttone, plate.tmix);
}
static void engine_init_common(const Patch *p, int clear_fx)
{
    static const uint8_t cc[4] = BANK_CC_DEFAULT;
    syn = (Engine){0};
    make_tables();
    engine_set(p);
    if (clear_fx) {
        chorus_legacy(1);
        plate_legacy(1);
    }
    syn.play_mode = syn.play_mode_t;
    for (int i = 0; i < 4; i++) {
        Settings *s = &syn.target[i];
        syn.gain[i] = (Gains){s->mix, s->base, s->pd, s->pm};
        syn.pdsrc[i] = s->pdsrc;
        syn.pmsrc[i] = s->pmsrc;
        syn.pmmodsrc[i] = s->pm_modsrc;
        syn.pmmod[i] = s->pm_modsrc == NONE ? 0.f : s->pm_mod;
        syn.speed[i] = s->rate;
        syn.ccmap[i] = cc[i];
    }
    syn.f_cutoff = syn.f_cutoff_t;
    syn.f_res = syn.f_res_t;
    syn.f_drive = syn.f_drive_t;
    for (int i = 0; i < 4; i++) {
        syn.f_src[i] = syn.f_tsrc[i];
        syn.f_depth[i] = syn.f_tsrc[i] == NONE ? 0.f : syn.f_tdepth[i];
    }
}
void engine_init(const Patch *p)
{
    engine_init_common(p, 1);
}
/* v3 snapshot wrappers: the v2 prefix uses engine_set/init, Ratio/Fine/Level routes
 * come from msrc/mdepth, Chorus A from fx[0..3] and Plate C from fx[4..7].
 * A 97-byte local Patch keeps strict aliasing clean and avoids copying the 17.8 KB
 * bank in the audio interrupt. */
static void set_v3_routes(const PatchV3 *p)
{
    for (int r = 0; r < MSRC_ROWS; r++) {
        int lim = r == MSRC_RATIO ? 24 : 100;
        for (int i = 0; i < 4; i++) {
            int s = p->msrc[r][i];
            syn.rt_tsrc[r][i] = control_source(s) ? s : NONE;
            syn.rt_tdepth[r][i] = clamp(p->mdepth[r][i], -lim, lim);
        }
    }
}

void engine_set_v3(const PatchV3 *p)
{
    Patch q;
    memcpy(&q, p, sizeof q);
    engine_set(&q);
    set_v3_routes(p);
    chorus_v3(p, 0);
    plate_v3(p, 0);
#if PRISME_BENCH_CASCADE
    bench_cascade(0);
#endif
}

void engine_init_v3(const PatchV3 *p)
{
    Patch q;
    memcpy(&q, p, sizeof q);
    /* The v3-specific initializers below clear FX once. Calling the legacy
     * initializer here as well used to clear both histories twice at boot. */
    engine_init_common(&q, 0);
    set_v3_routes(p);
    chorus_v3(p, 1);
    plate_v3(p, 1);
#if PRISME_BENCH_CASCADE
    bench_cascade(1);
#endif
}

/* P2.2/P2.3: the exact v3 prefix keeps its existing DSP. Appended v4 response
 * fields retarget active voices without resetting envelope progress. Neutral
 * ENV/Amp 0/0/100 and LFO OFF/depth 0 remain bit-exact v3. */
static void set_v4_response(const PatchV4 *p)
{
    for (int i = 0; i < 4; i++) {
        syn.env_vel_t[i] = clamp(p->env_vel[i], -100, 100) * .01f;
        syn.env_key_t[i] = clamp(p->env_key[i], -100, 100) * .01f;
        int src = p->lfo_rsrc[i];
        syn.lfo_rsrc_t[i] = control_source(src) ? src : NONE;
        syn.lfo_rdepth_t[i] = clamp(p->lfo_rdepth[i], -100, 100) * .01f;
    }
    syn.amp_vel_t = clamp(p->amp_vel, 0, 100) * .01f;
#if PRISME_BENCH_CASCADE
    /* Same isolated stress instrumentation style as bench_cascade(): exercise
     * both response polarities and a non-neutral Amp mix in the short target run. */
    syn.env_vel_t[0] = syn.env_key_t[0] = 1.f;
    syn.env_vel_t[1] = syn.env_key_t[1] = -1.f;
    syn.amp_vel_t = .5f;
    /* P2.3: auto/cross LFO links plus per-voice VEL and KEY Rate modulation. */
    syn.lfo_rsrc_t[0] = L1; syn.lfo_rdepth_t[0] = .25f;
    syn.lfo_rsrc_t[1] = L1; syn.lfo_rdepth_t[1] = -.25f;
    syn.lfo_rsrc_t[2] = VEL; syn.lfo_rdepth_t[2] = .25f;
    syn.lfo_rsrc_t[3] = KEY; syn.lfo_rdepth_t[3] = -.25f;
#endif
    response_retarget_all();
}

void engine_set_v4(const PatchV4 *p)
{
    PatchV3 v3;
    memcpy(&v3, p, sizeof v3);
    engine_set_v3(&v3);
    set_v4_response(p);
}

void engine_init_v4(const PatchV4 *p)
{
    PatchV3 v3;
    memcpy(&v3, p, sizeof v3);
    engine_init_v3(&v3);
    set_v4_response(p);
}

/* Bank CC map and controller input are bounded: only 0..119 may be assigned
   and raw values are clamped to 0..127. Engine smoothing turns them into
   X1..X4 in 0..1; a remap approaches the new controller from the current
   value instead of jumping. */
void engine_cc_map(const uint8_t extcc[4])
{
    if (!extcc)
        return;
    for (int i = 0; i < 4; i++)
        syn.ccmap[i] = extcc[i] < 120 ? extcc[i] : 0;
}
void engine_cc(int controller, int value)
{
    if (controller < 0 || controller >= 120)
        return;
    if (value < 0)
        value = 0;
    else if (value > 127)
        value = 127;
    syn.ccraw[controller] = (uint8_t)value;
}
/* 14-bit bend: 8192 is centre, 0 and 16383 give symmetric -1 and +1. */
void engine_bend(int value)
{
    if (value < 0)
        value = 0;
    else if (value > 16383)
        value = 16383;
    syn.bend_target = value < 8192 ? (value - 8192) * (1.f / 8192.f)
                                   : (value - 8192) * (1.f / 8191.f);
}
void engine_midi(uint32_t pkt)
{
    int status = (pkt >> 8) & 255, data = (pkt >> 16) & 127, val = (pkt >> 24) & 127;
    int cmd = status & 240, id = 32 + (status & 15) * 128 + data;
    if (cmd == 144 || cmd == 128)
        engine_note(id, data, cmd == 144 ? val : 0);
    else if (cmd == 176) {
        if (data == 120 || data == 123)
            engine_stop();
        else
            engine_cc(data, val);
    } else if (cmd == 224)
        engine_bend((val << 7) | data);
}
int engine_count(void)
{
    int n = 0;
    for (int i = 0; i < VOICES; i++)
        n += syn.v[i].active;
    return n;
}
static int note_key(int midi)
{
    int key = midi - 60;
    if (key < -96)
        key = -96;
    else if (key > 96)
        key = 96;
    return key;
}
/* Start releasing one voice. Normal keeps the v1 linear decrement; curved
 * modes record the current level and start their release progress at zero. */
static void voice_release(Voice *v)
{
    if (!v->held)
        return;
    v->held = 0;
    v->gliding = 0;
    v->glide_pos = 0.f;
    v->glide_len = 0.f;
    v->pitch_from = v->pitch;
    v->pitch_target = v->pitch;
    Response *resp = &syn.resp[v->slot];
    for (int j = 0; j < 4; j++) {
        Osc *o = &v->op[j];
        Settings *s = &syn.target[j];
        float release_step = s->r / resp->key_scale[j];
        o->emode = s->emode;
        o->estart = o->env;
        if (s->emode == ENV_NORMAL) {
            o->release = o->estart * release_step;
        } else {
            o->epos = 0.f;
        }
    }
}
/* New note in a voice slot. Glide starts from start_pitch (a tied
 * transition) toward midi, interpolating semitones linearly per control tick. */
static void voice_start(Voice *v, int slot, int id, int midi, int velocity,
                        float start_pitch, int allow_glide)
{
    float tail = v->active ? v->last : 0.f;
    int was_active = v->active;
    float keep_pan = v->pan;
    float hz = 440 * fm_exp2f((midi - 69) / 12.f);
    int gliding = 0;
    float len = 0.f;
    if (allow_glide && syn.glide > 0 && start_pitch != (float)midi) {
        len = (float)glide_ms(syn.glide) * ((float)FS / (1000.f * TICK));
        if (len < 1.f)
            len = 1.f;
        gliding = 1;
        hz = 440 * fm_exp2f((start_pitch - 69.f) / 12.f);
    }
    float pan = was_active ? keep_pan
                           : (syn.play_mode == PLAY_MONO ? 0.f : voice_pan[slot] * syn.spread_t);
    float start = gliding ? start_pitch : (float)midi;
    *v = (Voice){.hz = hz,
                 .velocity = velocity / 127.f,
                 .key = (float)note_key(midi),
                 .age = ++syn.age,
                 .id = id,
                 .active = 1,
                 .held = 1,
                 .tail = tail,
                 .level = velocity / 127.f,
                 .pan = pan,
                 .pitch = start,
                 .pitch_from = start,
                 .pitch_target = (float)midi,
                 .glide_pos = 0.f,
                 .glide_len = len,
                 .slot = slot,
                 .gliding = gliding};
    int fmode = syn.f_on_t ? (syn.f_model_t == FILTER_LADDER ? FILTER_LADDER_MODE : FILTER_K35_MODE)
                           : FILTER_OFF_MODE;
    filter_start(&v->filter, fmode);
    for (int i = 0; i < 4; i++) {
        v->op[i].shape = syn.target[i].wa;
        v->op[i].emode = syn.target[i].emode;
        v->mout[i] = syn.gain[i].mix;
    }
    response_snap(v);
    lfo_rate_snap(v);
}
/* Tied pitch change: keeps phase and envelopes, gliding in semitones when
 * Glide is on, or snaps to the new note's exact v1 frequency. */
static void voice_pitch(Voice *v, int midi, int tied)
{
    v->key = (float)note_key(midi);
    float target = (float)midi;
    if (tied && syn.glide > 0 && v->pitch != target) {
        float len = (float)glide_ms(syn.glide) * ((float)FS / (1000.f * TICK));
        if (len < 1.f)
            len = 1.f;
        v->pitch_from = v->pitch;
        v->pitch_target = target;
        v->glide_pos = 0.f;
        v->glide_len = len;
        v->gliding = 1;
    } else {
        v->pitch = target;
        v->pitch_from = target;
        v->pitch_target = target;
        v->glide_pos = 0.f;
        v->glide_len = 0.f;
        v->gliding = 0;
        v->hz = 440 * fm_exp2f((midi - 69) / 12.f);
    }
    /* Legato keeps envelope phase/progress and the original velocity, but Key
     * Follow retargets from the new note without resetting the voice. */
    response_retarget(v);
}
static void mono_remove_at(int idx)
{
    for (int k = idx; k + 1 < syn.mono_count; k++)
        syn.mono[k] = syn.mono[k + 1];
    syn.mono_count--;
}
static void mono_remove_id(int id)
{
    for (int k = 0; k < syn.mono_count; k++)
        if (syn.mono[k].id == id) {
            mono_remove_at(k);
            return;
        }
}
static void mono_push(int id, int midi, int velocity)
{
    mono_remove_id(id);
    if (syn.mono_count >= MONO_MAX) {
        for (int k = 1; k < MONO_MAX; k++)
            syn.mono[k - 1] = syn.mono[k];
        syn.mono_count = MONO_MAX - 1;
    }
    syn.mono[syn.mono_count++] = (MonoNote){id, midi, velocity};
}
/* Poly -> Mono: keep the newest held voice (last-note priority), build the
 * held-note order for returns, and release the older held voices smoothly. */
static void enter_mono(void)
{
    static const int order[VOICES] = {0, 2, 1, 3};
    int held[VOICES], n = 0;
    for (int k = 0; k < VOICES; k++) {
        int i = order[k];
        if (syn.v[i].active && syn.v[i].held)
            held[n++] = i;
    }
    for (int a = 1; a < n; a++) {
        int cur = held[a], b = a - 1;
        while (b >= 0 && syn.v[held[b]].age > syn.v[cur].age) {
            held[b + 1] = held[b];
            b--;
        }
        held[b + 1] = cur;
    }
    syn.mono_count = 0;
    for (int k = 0; k < n; k++) {
        Voice *v = &syn.v[held[k]];
        int midi = clamp((int)v->key + 60, 0, 127);
        int vel = clamp((int)(v->velocity * 127.f + .5f), 1, 127);
        mono_push(v->id, midi, vel);
    }
    if (n) {
        syn.mono_voice = held[n - 1];
        for (int k = 0; k + 1 < n; k++)
            voice_release(&syn.v[held[k]]);
    }
}
static void enter_poly(void)
{
    syn.mono_count = 0;
}
static void apply_play_mode(void)
{
    if (syn.play_mode == syn.play_mode_t)
        return;
    if (syn.play_mode_t == PLAY_MONO)
        enter_mono();
    else
        enter_poly();
    syn.play_mode = syn.play_mode_t;
}
static void mono_note(int id, int midi, int velocity)
{
    if (!velocity) {
        int idx = -1;
        for (int k = 0; k < syn.mono_count; k++)
            if (syn.mono[k].id == id) {
                idx = k;
                break;
            }
        if (idx < 0)
            return;
        int was_top = idx == syn.mono_count - 1;
        mono_remove_at(idx);
        if (!was_top)
            return;
        Voice *v = &syn.v[syn.mono_voice];
        if (syn.mono_count > 0) {
            MonoNote *n = &syn.mono[syn.mono_count - 1];
            if (syn.legato && v->active && v->held) {
                v->id = n->id;
                voice_pitch(v, n->midi, 1);
            } else {
                float start = (v->active && syn.glide > 0) ? v->pitch : (float)n->midi;
                voice_start(v, syn.mono_voice, n->id, n->midi, n->velocity, start,
                            v->active && syn.glide > 0);
            }
        } else {
            voice_release(v);
        }
        return;
    }
    int had = syn.mono_count > 0;
    mono_push(id, midi, velocity);
    Voice *v = &syn.v[syn.mono_voice];
    if (!had)
        voice_start(v, syn.mono_voice, id, midi, velocity, (float)midi, 0);
    else if (syn.legato && v->active && v->held) {
        v->held = 1;
        v->id = id;
        voice_pitch(v, midi, 1);
    } else {
        float start = (v->active && syn.glide > 0) ? v->pitch : (float)midi;
        voice_start(v, syn.mono_voice, id, midi, velocity, start,
                    syn.glide > 0 && v->active);
    }
}
void engine_note(int id, int midi, int velocity)
{
    apply_play_mode();
    if (velocity < 0)
        velocity = 0;
    else if (velocity > 127)
        velocity = 127;
    if (syn.play_mode == PLAY_MONO) {
        mono_note(id, midi, velocity);
        return;
    }
    if (!velocity) {
        for (int i = 0; i < VOICES; i++) {
            Voice *a = &syn.v[i];
            if (a->active && a->id == id && a->held)
                voice_release(a);
        }
        return;
    }
    /* Repeated note-on for the same key/channel retriggers its voice. */
    for (int i = 0; i < VOICES; i++) {
        Voice *a = &syn.v[i];
        if (a->active && a->id == id && a->held) {
            voice_start(a, i, id, midi, velocity, (float)midi, 0);
            return;
        }
    }
    /* A new phrase starts when no note is held. With stereo spread on,
       detached phrases alternate their L/R preference; neutral spread keeps
       the v1 slot order exactly. Overlapping notes keep the phrase's order,
       so pairs always land one on each side. */
    static const int order_l[VOICES] = {0, 2, 1, 3};
    static const int order_r[VOICES] = {2, 0, 3, 1};
    int held_count = 0;
    for (int i = 0; i < VOICES; i++)
        held_count += syn.v[i].active && syn.v[i].held;
    if (held_count == 0) {
        syn.phrase_order = syn.spread_t != 0.f ? syn.poly_turn : 0;
        if (syn.spread_t != 0.f)
            syn.poly_turn ^= 1;
    }
    const int *order = syn.phrase_order ? order_r : order_l;
    /* Free voices first, in pair order for the two-core split; otherwise
       released voices before held ones, then Oldest or Quietest. */
    Voice *v = 0;
    int slot = -1;
    for (int k = 0; k < VOICES; k++)
        if (!syn.v[order[k]].active) {
            slot = order[k];
            v = &syn.v[slot];
            break;
        }
    if (!v) {
        int best_prio = 3;
        for (int i = 0; i < VOICES; i++) {
            Voice *a = &syn.v[i];
            int prio = a->held ? 2 : 1;
            int better = 0;
            if (!v || prio < best_prio)
                better = 1;
            else if (prio == best_prio) {
                if (syn.steal_mode == STEAL_QUIETEST) {
                    if (a->level < v->level)
                        better = 1;
                    else if (a->level == v->level && a->age < v->age)
                        better = 1;
                } else if (a->age < v->age)
                    better = 1;
            }
            if (better) {
                v = a;
                slot = i;
                best_prio = prio;
            }
        }
    }
    voice_start(v, slot, id, midi, velocity, (float)midi, 0);
}

/* Control endpoints every 32 samples. Ramp the actual audio values between
   endpoints. A re-route goes through zero, including when reversed mid-fade. */
static float approach(float a, float b, float k)
{
    float delta = b - a;
    return fm_fabsf(delta) < .000001f ? b : a + k * delta;
}
static float route(int *src, int next, float a, float b)
{
    if (*src != next) {
        if (fm_fabsf(a) > .00001f)
            return a * .45f;
        *src = next;
    }
    return approach(a, b, .135f);
}
typedef struct {
    Gains g, step;
    float env, de, lfo, dl, inc, di;
    float pmmod, dpmmod, x, dx;
    int pdsrc, pmsrc, pmmodsrc, wa, wb;
} Lane;
static Gains endpoint[4];
static float pmmod_end[4], xend[4], bendf[4];
static float f_cut_end, f_res_end, f_drive_end, f_cutdepth_end[4];

/* End-of-tick source values for cutoff modulation, using the same source
 * catalogue and scales as the lane interpolation. KEY is the unclipped
 * Voice.key/48 semitone offset, so at depth 100 % the cutoff follows one
 * octave per octave for every MIDI note; only the final summed cutoff is
 * bounded to 50 Hz..18 kHz. (PM Mod keeps the bounded key_norm law.) */
static float cut_source_end(int src, Voice *v)
{
    if (src >= E1 && src <= E4)
        return syn.resp[v->slot].env_out[src - E1];
    if (src >= L1 && src <= L4)
        return v->op[src - L1].last;
    if (src >= X1 && src <= X4)
        return xend[src - X1];
    if (src == VEL)
        return v->velocity;
    if (src == KEY)
        return v->key * (1.f / 48.f);
    return 0.f;
}

/* Lot 12 v3 route source value: unipolar E1..4, VEL, X1..4 in [0,1], bipolar L1..4 in
 * [-1,+1], KEY centred on C4 in [-1,+1] (bounded so routes stay inside domain). */
static float route_src_val(int src, Voice *v)
{
    if (src >= E1 && src <= E4)
        return syn.resp[v->slot].env_out[src - E1];
    if (src >= L1 && src <= L4)
        return v->op[src - L1].last;
    if (src >= X1 && src <= X4)
        return xend[src - X1];
    if (src == VEL)
        return v->velocity;
    if (src == KEY)
        return key_norm(v->key);
    return 0.f;
}

static int prepare(Voice *v, Lane *l, const Gains *end)
{
    int alive = 0;
    if (v->gliding) {
        v->glide_pos += 1.f;
        if (v->glide_pos >= v->glide_len) {
            v->pitch = v->pitch_target;
            v->pitch_from = v->pitch_target;
            v->gliding = 0;
            v->glide_pos = 0.f;
            v->glide_len = 0.f;
        } else {
            float u = v->glide_pos / v->glide_len;
            v->pitch = v->pitch_from + (v->pitch_target - v->pitch_from) * u;
        }
        v->hz = 440 * fm_exp2f((v->pitch - 69.f) / 12.f);
    }
    float ptarget = syn.play_mode == PLAY_MONO ? 0.f : voice_pan[v->slot] * syn.spread_t;
    float oldpan = v->pan;
    float newpan = approach(oldpan, ptarget, .135f);
    if (ptarget == 0.f && fm_fabsf(newpan) < 1e-5f)
        newpan = 0.f; /* exact L == R once a centre move has settled */
    v->pan = newpan;
    float l0, r0, l1, r1;
    pan_gains(oldpan, &l0, &r0);
    pan_gains(newpan, &l1, &r1);
    v->panl = l0;
    v->panr = r0;
    v->pan_dl = (l1 - l0) * (1.f / TICK);
    v->pan_dr = (r1 - r0) * (1.f / TICK);

    /* Smooth live response targets once per control tick. env_out remains the
     * previous scaled endpoint until each operator below publishes its new one. */
    Response *resp = &syn.resp[v->slot];
    for (int i = 0; i < 4; i++) {
        resp->env_gain[i] = approach(resp->env_gain[i], resp->env_target[i], .135f);
        resp->key_scale[i] = approach(resp->key_scale[i], resp->key_target[i], .135f);
    }
    resp->amp_end = approach(resp->amp_gain, resp->amp_target, .135f);
    resp->amp_step = (resp->amp_end - resp->amp_gain) * (1.f / TICK);

    /* P2.3: sample every Rate source before ANY of the four LFO phases or
     * envelopes advances. Auto/cross links therefore use the same previous
     * tick endpoints, independent of operator order. */
    float rate_target[4];
    uint8_t rate_active[4];
    LfoRate *lr = &syn.lfo_rate[v->slot];
    LfoCache *cache = &syn.lfo_cache[v->slot];
    for (int i = 0; i < 4; i++) {
        int src = syn.lfo_rsrc_t[i];
        float depth = syn.lfo_rdepth_t[i];
        rate_active[i] = src != NONE && depth != 0.f;
        rate_target[i] = rate_active[i]
                       ? cached_lfo_increment(syn.speed[i], cache, i, depth * 4.f * route_src_val(src, v))
                       : syn.speed[i];
    }

    /* v3 Ratio/Fine/Level routes (32-sample tick). Source values are per voice (own
     * envelopes, LFOs, velocity, note key, smoothed CC X1..X4). Contributions go
     * through the existing route() crossfade-to-zero and approach() smoothing.
     * OFF (NONE) targets zero while keeping stored mdepth untouched. */
    float rpf[4], lvl_off[4];
    int lvl_on[4];
    for (int j = 0; j < 4; j++) {
        for (int r = 0; r < MSRC_ROWS; r++) {
            int ts = syn.rt_tsrc[r][j];
            float target = 0.f;
            if (ts != NONE) {
                float sv = route_src_val(ts, v);
                target = r == MSRC_LEVEL ? syn.rt_tdepth[r][j] * .01f * sv
                                        : (float)syn.rt_tdepth[r][j] * sv;
            }
            v->rcur[r][j] = route(&v->rsrc[r][j], ts, v->rcur[r][j], target);
        }
        float sems = v->rcur[MSRC_RATIO][j] + v->rcur[MSRC_FINE][j] * .01f;
        rpf[j] = sems == 0.f ? 1.f : fm_exp2f(sems * (1.f / 12.f));
        lvl_off[j] = v->rcur[MSRC_LEVEL][j];
        lvl_on[j] = !(v->rsrc[MSRC_LEVEL][j] == NONE && lvl_off[j] == 0.f);
    }
    for (int i = 0; i < 4; i++) {
        Osc *o = &v->op[i];
        Settings *s = &syn.target[i];
        Lane *q = &l[i];
        float attack_step = s->a / resp->key_scale[i];
        float decay_step = s->d / resp->key_scale[i];
        float release_step = s->r / resp->key_scale[i];
        q->env = resp->env_out[i];
        int em = s->emode;
        if (o->emode != em) {
            if (!v->held) {
                o->estart = o->env;
                if (em == ENV_NORMAL)
                    o->release = o->estart * release_step;
                else {
                    o->epos = 0.f;
                }
            } else if (o->stage != HOLD) {
                o->estart = o->env;
                o->epos = 0.f;
            }
            o->emode = em;
        }
        if (!v->held) {
            if (o->emode == ENV_NORMAL) {
                o->release = o->estart * release_step;
                o->env = fm_maxf(0, o->env - o->release);
            } else {
                o->epos += release_step;
                if (o->epos >= 1.f) {
                    o->epos = 1.f;
                    o->env = 0.f;
                } else {
                    o->env = o->estart * env_curve(o->emode, ENV_STAGE_RELEASE, o->epos);
                }
            }
        } else if (o->emode == ENV_NORMAL) {
            if (o->stage == RISE) {
                o->env = unit(o->env + attack_step);
                if (o->env >= 1)
                    o->stage = FALL;
            } else if (o->stage == FALL) {
                o->env = o->env < s->s ? approach(o->env, s->s, .12f)
                                       : fm_maxf(s->s, o->env - (1 - s->s) * decay_step);
                if (o->env <= s->s)
                    o->stage = HOLD;
            } else
                o->env = approach(o->env, s->s, .12f);
        } else {
            if (o->stage == RISE) {
                o->epos += attack_step;
                if (o->epos >= 1.f) {
                    o->env = 1.f;
                    o->epos = 0.f;
                    o->estart = 1.f;
                    o->stage = FALL;
                } else {
                    o->env = o->estart + (1.f - o->estart) *
                                             env_curve(o->emode, ENV_STAGE_ATTACK, o->epos);
                }
            } else if (o->stage == FALL) {
                o->epos += decay_step;
                if (o->epos >= 1.f) {
                    o->env = s->s;
                    o->epos = 0.f;
                    o->stage = HOLD;
                } else {
                    o->env = s->s + (o->estart - s->s) *
                                        env_curve(o->emode, ENV_STAGE_DECAY, o->epos);
                }
            } else
                o->env = approach(o->env, s->s, .12f);
        }
        float env_out = o->env * resp->env_gain[i];
        q->de = (env_out - q->env) / TICK;
        resp->env_out[i] = env_out;
        alive |= o->env > 0;
        int rate_on = rate_active[i];
        if (rate_on && !lr->active[i] && lr->mix[i] == 0.f) {
            /* Live OFF -> Rate activation starts aligned with the legacy phase;
             * note-on initialization was already done by lfo_rate_snap(). */
            lr->phase[i] = s->reset ? o->lfo : syn.freephase[i];
        }
        if (s->reset != lr->reset[i]) {
            /* Start mode changes crossfade into the newly selected phase law. */
            lr->phase[i] = s->reset ? 0.f : syn.freephase[i];
            lr->mix[i] = 0.f;
        }
        lr->active[i] = (uint8_t)rate_on;
        lr->reset[i] = (uint8_t)s->reset;

        /* The legacy phase always advances exactly as before, including during
         * a crossfade, so a settled OFF return is sample-aligned. */
        o->lfo += syn.speed[i];
        if (o->lfo >= 1)
            o->lfo -= 1;
        q->lfo = o->last;
        if (!rate_on && lr->mix[i] == 0.f) {
            lr->rate[i] = syn.speed[i];
            o->last = slow_wave(s->shape, s->reset ? o->lfo : syn.freephase[i]);
        } else {
            lr->rate[i] = approach(lr->rate[i], rate_target[i], .10f);
            lr->mix[i] = approach(lr->mix[i], rate_on ? 1.f : 0.f, .10f);
            lr->phase[i] += lr->rate[i];
            if (lr->phase[i] >= 1.f)
                lr->phase[i] -= 1.f;
            float modulated = slow_wave(s->shape, lr->phase[i]);
            if (lr->mix[i] <= 0.f) {
                o->last = slow_wave(s->shape, s->reset ? o->lfo : syn.freephase[i]);
            } else if (lr->mix[i] >= 1.f) {
                o->last = modulated;
            } else {
                float legacy = slow_wave(s->shape, s->reset ? o->lfo : syn.freephase[i]);
                o->last = legacy + (modulated - legacy) * lr->mix[i];
            }
        }
        q->dl = (o->last - q->lfo) / TICK;

        float hz = v->hz * s->pitch;
        if (rpf[i] != 1.f)
            hz *= rpf[i];
        if (bendf[i] != 1.f)
            hz *= bendf[i];
        float inc = fm_minf(hz / FS, .45f);
        if (!o->inc)
            o->inc = inc;
        q->inc = o->inc;
        o->inc = approach(o->inc, inc, .18f);
        q->di = (o->inc - q->inc) / TICK;
        q->wa = s->wa;
        q->wb = s->wb;
        q->pdsrc = syn.pdsrc[i];
        q->pmsrc = syn.pmsrc[i];
        q->pmmodsrc = syn.pmmodsrc[i];
        q->pmmod = syn.pmmod[i];
        q->dpmmod = (pmmod_end[i] - q->pmmod) / TICK;
        q->x = syn.x[i];
        q->dx = (xend[i] - q->x) / TICK;
        q->g = syn.gain[i];
        /* Reduce the index above 1.8 kHz, allowing for the faster
           modulator. This softens aliasing without promising a band limit.
           The actual played frequencies include per-operator bend. */
        float f = o->inc;
        if (q->pmsrc >= O1 && q->pmsrc <= O4 && (end[i].pm != 0 || q->g.pm != 0)) {
            int k = q->pmsrc - O1;
            float mf = v->hz * syn.target[k].pitch;
            if (bendf[k] != 1.f)
                mf *= bendf[k];
            f = fm_maxf(f, mf / FS);
        }
        float guard = fm_minf(1, (1800.f / FS) / f);
        if (!o->guard)
            o->guard = guard;
        float g = approach(o->guard, guard, .2f);
        q->g.base *= o->guard;
        q->g.pd *= o->guard;
        q->g.pm *= o->guard;
        /* Level route scales only output mix gain (bounded 0..1), never PM index
         * excursion (base/pd/pm gains below keep their exact v2 expressions). */
        float mix_end = end[i].mix;
        if (lvl_on[i]) {
            float mt = end[i].mix + lvl_off[i];
            if (mt < 0.f) mt = 0.f;
            else if (mt > 1.f) mt = 1.f;
            mix_end = mt;
            q->g.mix = v->mout[i];
        }
        v->mout[i] = mix_end;
        q->step = (Gains){(mix_end - q->g.mix) / TICK, (end[i].base * g - q->g.base) / TICK,
                          (end[i].pd * g - q->g.pd) / TICK, (end[i].pm * g - q->g.pm) / TICK};
        o->guard = g;
    }
    int fmode = syn.f_on_t ? (syn.f_model_t == FILTER_LADDER ? FILTER_LADDER_MODE : FILTER_K35_MODE)
                           : FILTER_OFF_MODE;
    if (v->filter.drain)
        fmode = FILTER_OFF_MODE;
    if (fmode != FILTER_OFF_MODE || v->filter.mode != FILTER_OFF_MODE) {
        float u = f_cut_end;
        for (int k = 0; k < 4; k++) {
            int src = syn.f_src[k];
            float d = f_cutdepth_end[k];
            if (d != 0.f && src != NONE)
                u += d * cut_source_end(src, v) * (4.f * FILTER_INV_SPAN);
        }
        if (u < 0.f)
            u = 0.f;
        else if (u > 1.f)
            u = 1.f;
        filter_tick(&v->filter, fmode, u, f_res_end, syn.f_drive, f_drive_end);
    }
    return alive;
}
/* Each modulation read uses the previous sample, even for a self-loop.
   No flash calls or scratch shared between voices inside this kernel. */
static PLAT_RAM_CODE void kernel(Voice *v, Lane *l, float *bus, float *bus_r)
{
    float src[SOURCES], next[4];
    float pl = v->panl, pr = v->panr, acc = 0.f;
    Response *resp = &syn.resp[v->slot];
    float amp = resp->amp_gain, amp_step = resp->amp_step;
    src[0] = 0;
    for (int i = 0; i < 4; i++)
        src[O1 + i] = v->history[i];
    src[VEL] = v->velocity;
    src[KEY] = key_norm(v->key);
    for (int n = 0; n < TICK; n++) {
        float sum = 0;
        for (int i = 0; i < 4; i++) {
            Lane *q = &l[i];
            src[E1 + i] = q->env += q->de;
            src[L1 + i] = q->lfo += q->dl;
            src[X1 + i] = unit(q->x += q->dx);
        }
        for (int i = 0; i < 4; i++) {
            Osc *o = &v->op[i];
            Lane *q = &l[i];
            float phase = o->phase;
            float d = unit(q->g.base + q->g.pd * src[q->pdsrc]);
            float pm = q->g.pm * src[q->pmsrc];
            if (q->pmmodsrc != NONE && q->pmmod != 0)
                pm *= pm_mod_factor(q->pmmodsrc, q->pmmod, src[q->pmmodsrc]);
            float x = wave(warp(o->shape, phase, d) + pm) * q->env;
            next[i] = x;
            sum += x * q->g.mix;
            phase += q->inc;
            if (phase >= 1) {
                phase -= 1;
                o->parity ^= 1;
                o->shape = o->parity ? q->wb : q->wa;
            }
            o->phase = phase;
            q->inc += q->di;
            q->g.mix += q->step.mix;
            q->g.base += q->step.base;
            q->g.pd += q->step.pd;
            q->g.pm += q->step.pm;
            q->pmmod += q->dpmmod;
        }
        for (int i = 0; i < 4; i++)
            src[O1 + i] = next[i];
        /* Amp Velocity replaces only the existing pre-filter velocity mix.
         * src[VEL] above and every VEL modulation route remain independent. */
        float dry = sum * amp;
        amp += amp_step;
#ifdef PLAT_HOST
        host_dry[n] = dry;
#endif
        if (v->filter.mode != FILTER_OFF_MODE)
            dry = filter_sample(&v->filter, dry);
        v->last = dry + v->tail;
        v->tail *= .947f;
        acc += fm_fabsf(v->last);
        bus[n] += v->last * pl;
        bus_r[n] += v->last * pr;
        pl += v->pan_dl;
        pr += v->pan_dr;
    }
    float avg = acc * (1.f / TICK);
    float lv = v->level + (avg - v->level) * .2f;
    v->level = lv < 0.f ? 0.f : lv;
    for (int i = 0; i < 4; i++)
        v->history[i] = src[O1 + i];
    if (v->tail < .000001f && v->tail > -.000001f)
        v->tail = 0;
}

static PLAT_RAM_CODE void render_range(Voice *voices, int count, float *bus, float *bus_r)
{
    for (int j = 0; j < TICK; j++) {
        bus[j] = 0;
        bus_r[j] = 0;
    }
    for (int i = 0; i < count; i++) {
        Voice *v = &voices[i];
        if (!v->active)
            continue;
        if (!v->held && v->filter.mode != FILTER_OFF_MODE &&
            v->tail_ticks >= FILTER_TAIL_MAX_TICKS - FILTER_FADE_TICKS - 1)
            v->filter.drain = 1;
        Lane l[4];
        int alive = prepare(v, l, endpoint);
        kernel(v, l, bus, bus_r);
        syn.resp[v->slot].amp_gain = syn.resp[v->slot].amp_end;
        if (alive || v->held)
            v->tail_ticks = 0;
        else if (!v->tail) {
            if (v->filter.mode == FILTER_OFF_MODE) {
                v->active = 0;
            } else {
                int ring = fm_fabsf(v->filter.z[0]) > FILTER_TAIL_THRESHOLD ||
                           fm_fabsf(v->filter.z[1]) > FILTER_TAIL_THRESHOLD ||
                           fm_fabsf(v->filter.z[2]) > FILTER_TAIL_THRESHOLD ||
                           fm_fabsf(v->filter.z[3]) > FILTER_TAIL_THRESHOLD;
                if (!ring || ++v->tail_ticks >= FILTER_TAIL_MAX_TICKS) {
                    v->filter.z[0] = v->filter.z[1] = v->filter.z[2] = v->filter.z[3] = 0.f;
                    v->active = 0;
                }
            }
        }
    }
}
#if FM1B_CPU2
static Voice work[VOICES / 2];
static Response work_response[VOICES / 2];
static LfoRate work_lfo_rate[VOICES / 2];
static float aux[TICK], aux_r[TICK]; /* private stereo buses for the second core */
static void worker(uint32_t arg)
{
    (void)arg;
    PLAT_FAR(render_range)(work, VOICES / 2, aux, aux_r);
}
#endif
void engine_render(int32_t *lr, uint32_t n, uint32_t master)
{
    apply_play_mode();
    /* app_render always passes a multiple of TICK. */
    for (uint32_t off = 0; off < n; off += TICK) {
        float bus[TICK], bus_r[TICK];
        for (int i = 0; i < 4; i++) {
            Settings *s = &syn.target[i];
            Gains *g = &syn.gain[i];
            endpoint[i] = (Gains){approach(g->mix, s->mix, .16f), approach(g->base, s->base, .135f),
                                  route(&syn.pdsrc[i], s->pdsrc, g->pd, s->pd),
                                  route(&syn.pmsrc[i], s->pmsrc, g->pm, s->pm)};
            pmmod_end[i] = route(&syn.pmmodsrc[i], s->pm_modsrc, syn.pmmod[i],
                                 s->pm_modsrc == NONE ? 0.f : s->pm_mod);
            syn.speed[i] = approach(syn.speed[i], s->rate, .10f);
            syn.freephase[i] += syn.speed[i];
            if (syn.freephase[i] >= 1)
                syn.freephase[i] -= 1;
        }
        syn.bend = approach(syn.bend, syn.bend_target, .135f);
        for (int k = 0; k < 4; k++) {
            Settings *s = &syn.target[k];
            bendf[k] = (syn.bend != 0 && s->bend_oct != 0) ? fm_exp2f(syn.bend * s->bend_oct) : 1.f;
        }
        for (int k = 0; k < 4; k++) {
            float value = syn.ccraw[syn.ccmap[k]] * (1.f / 127.f);
            xend[k] = approach(syn.x[k], value, .135f);
            if (xend[k] < 0)
                xend[k] = 0;
            else if (xend[k] > 1)
                xend[k] = 1;
        }
        f_cut_end = approach(syn.f_cutoff, syn.f_cutoff_t, .135f);
        f_res_end = approach(syn.f_res, syn.f_res_t, .135f);
        f_drive_end = approach(syn.f_drive, syn.f_drive_t, .135f);
        for (int k = 0; k < 4; k++) {
            int ts = syn.f_tsrc[k];
            f_cutdepth_end[k] = route(&syn.f_src[k], ts, syn.f_depth[k],
                                      ts == NONE ? 0.f : syn.f_tdepth[k]);
        }
#if FM1B_CPU2
        /* Commit the worker's copy only on success. A missed job must not
           advance a partially rendered voice twice. */
        int split = plat_cpu2_on() && (syn.v[2].active || syn.v[3].active);
        if (split) {
            for (int i = 0; i < VOICES / 2; i++) {
                work[i] = syn.v[2 + i];
                work_response[i] = syn.resp[2 + i];
                work_lfo_rate[i] = syn.lfo_rate[2 + i];
            }
            split = plat_cpu2_run(worker, 0);
        }
        if (split) {
            PLAT_FAR(render_range)(syn.v, 2, bus, bus_r);
            if (plat_cpu2_wait()) {
                for (int i = 0; i < 2; i++) {
                    work[i] = syn.v[2 + i];
                    syn.resp[2 + i] = work_response[i];
                    syn.lfo_rate[2 + i] = work_lfo_rate[i];
                    /* The multiplier cache is disposable: invalidate instead of
                     * copying it every tick. Fallback recomputes identical bits. */
                    for (int j = 0; j < 4; j++)
                        syn.lfo_cache[2 + i].exponent[j] = 9.f;
                }
                worker(0);
            }
            for (int i = 0; i < 2; i++)
                syn.v[2 + i] = work[i];
            for (int i = 0; i < TICK; i++) {
                bus[i] += aux[i];
                bus_r[i] += aux_r[i];
            }
        } else
#endif
            PLAT_FAR(render_range)(syn.v, VOICES, bus, bus_r);
        for (int i = 0; i < 4; i++) {
            syn.gain[i] = endpoint[i];
            syn.pmmod[i] = pmmod_end[i];
        }
        syn.f_cutoff = f_cut_end;
        syn.f_res = f_res_end;
        syn.f_drive = f_drive_end;
        for (int k = 0; k < 4; k++) {
            syn.x[k] = xend[k];
            syn.f_depth[k] = f_cutdepth_end[k];
        }
#ifdef PLAT_HOST
        for (int j = 0; j < TICK; j++) {
            host_bus[j] = bus[j];
            host_bus_r[j] = bus_r[j];
        }
#endif
        /* Once per tick on CPU0, after both voice buses are summed and panned,
         * before DC blockers, MASTER and the output soft knee. No allocation. */
        PLAT_FAR(fx_chorus_double_process)(&chorus, bus, bus_r, TICK);
#ifdef PLAT_HOST
        for (int j = 0; j < TICK; j++) {
            host_fx[j] = bus[j];
            host_fx_r[j] = bus_r[j];
        }
#endif
        /* Plate C follows Chorus A on the same CPU0 stereo bus. Its wet-only
         * 22.05 kHz conversion never filters the dry path. */
        PLAT_FAR(fx_reverb_plate_half_process)(&plate, bus, bus_r, TICK);
#ifdef PLAT_HOST
        for (int j = 0; j < TICK; j++) {
            host_plate[j] = bus[j];
            host_plate_r[j] = bus_r[j];
        }
#endif
        for (int j = 0; j < TICK; j++) {
            syn.master += (master * (1.f / 4096) - syn.master) * .004f;
            syn.dc = bus[j] - syn.old + .9985f * syn.dc;
            syn.old = bus[j];
            float f = syn.dc * syn.master * .275f;
#ifdef PLAT_HOST
            host_pre[j] = f;
#endif
            /* Continuous soft knee above -6 dB, bounded below Q23 full scale. */
            float a = fm_fabsf(f);
            if (a > .5f)
                f = (f < 0 ? -1 : 1) * (1 - .25f / a);
            lr[2 * (off + j)] = (int32_t)(f * 8388607.f);
            syn.dc_r = bus_r[j] - syn.old_r + .9985f * syn.dc_r;
            syn.old_r = bus_r[j];
            float fr = syn.dc_r * syn.master * .275f;
#ifdef PLAT_HOST
            host_pre_r[j] = fr;
#endif
            float ar = fm_fabsf(fr);
            if (ar > .5f)
                fr = (fr < 0 ? -1 : 1) * (1 - .25f / ar);
            lr[2 * (off + j) + 1] = (int32_t)(fr * 8388607.f);
        }
        if (fm_fabsf(syn.dc) < 1e-20f)
            syn.dc = 0;
        if (fm_fabsf(syn.dc_r) < 1e-20f)
            syn.dc_r = 0;
    }
}
#ifdef PLAT_HOST
/* Read-only Chorus A clock probes for the Web resampler test (never target). */
int engine_probe_chorus_phase(void)
{
    return (int)(chorus.phase * 1048576.f);
}
int engine_probe_chorus_write(void)
{
    return chorus.w;
}
int engine_probe_x(int i)
{
    if (i < 0 || i >= 4)
        return 0;
    return (int)(syn.x[i] * 1000.f + .5f);
}
int engine_probe_bend(void)
{
    float b = syn.bend * 1000.f;
    return (int)(b + (b < 0 ? -.5f : .5f));
}
#endif
