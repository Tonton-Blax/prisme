/* PRISME 03 lot 10 — proposed v3 preset/bank data model and store budget protocol.
 *
 * Budget/validation probe only: not wired into prisme/engine.c, prisme/app.c or
 * prisme/app.h by lot 10. All types, sizes, domains and store state transitions
 * here are pure C99 and run identically on the host (against the unmodified BSP
 * device/storage.c on a simulated NOR flash), on the emulated pi32v2 target and
 * in WebAssembly. No platform or flash access happens during decode/validation;
 * store access goes exclusively through V3StoreIO (plat_store_* on target).
 */
#pragma once
#include <stdint.h>
#include <stddef.h>
#include "engine.h"

/* Prototype-free byte helpers: compile in both hosted (plat_host.c) and freestanding
 * unity (BSP chip/libc.c without hosted string.h) translation units. */
static inline void v3_memcpy(void *dst, const void *src, unsigned n)
{
    unsigned char *d = (unsigned char *)dst;
    const unsigned char *s = (const unsigned char *)src;
    for (unsigned i = 0; i < n; i++)
        d[i] = s[i];
}
static inline void v3_memset(void *dst, int c, unsigned n)
{
    unsigned char *d = (unsigned char *)dst;
    for (unsigned i = 0; i < n; i++)
        d[i] = (unsigned char)c;
}
static inline int v3_memcmp(const void *a, const void *b, unsigned n)
{
    const unsigned char *pa = (const unsigned char *)a, *pb = (const unsigned char *)b;
    for (unsigned i = 0; i < n; i++)
        if (pa[i] != pb[i])
            return (int)pa[i] - (int)pb[i];
    return 0;
}


#ifndef PLAT_STORE_MAX
#define PLAT_STORE_MAX 3840u
#endif

#define V3_BANK_VERSION_V1 0x50525301u
#define V3_BANK_VERSION_V2 0x50525302u
#define V3_BANK_VERSION_V3 0x50525303u
#define V3_GROUP_MAGIC 0x50524733u /* "PRG3" */
#define V3_FORMAT_VERSION 3u

#define V3_PRESETS 128u
#define V3_GROUPS 8u
#define V3_GROUP_SLOTS 16u
#define V3_GROUPS_PER_SET 8u
#define V3_SETS 2u
#define V3_NAME_LEN 8u
#define V3_MOD_DESTS 3u /* 0 Ratio, 1 Fine, 2 Level */
#define V3_FX_PARAMS 8u /* chorus: Rate, Depth, Width, Mix; plate: Size, Decay, Tone, Mix */

enum { V3_MOD_RATIO = 0, V3_MOD_FINE = 1, V3_MOD_LEVEL = 2 };
enum {
    V3_FX_CH_RATE = 0, V3_FX_CH_DEPTH, V3_FX_CH_WIDTH, V3_FX_CH_MIX,
    V3_FX_PL_SIZE, V3_FX_PL_DECAY, V3_FX_PL_TONE, V3_FX_PL_MIX
};

/* Historical object IDs 0, 1, 2 keep their exact meaning and flash offsets.
 * New group objects take fresh IDs 3..18 (never renumber OBJ_PANEL or OBJ_BLE). */
enum {
    V3_OBJ_BANK = 0,
    V3_OBJ_PANEL = 1,
    V3_OBJ_BLE = 2,
    V3_OBJ_GRP_BASE = 3, /* set 0 groups 0..7: 3..10; set 1 groups 0..7: 11..18 */
    V3_OBJ_NOBJ = 19
};

/* A/B pairs: map[i] is sector A, map[i] + 0x1000 is sector B (8 KiB per object). */
#define V3_STORE_MAP { \
    0xFC000u, 0xDC000u, 0xDE000u, \
    0x97000u, 0x99000u, 0x9B000u, 0x9D000u, 0x9F000u, 0xA1000u, 0xA3000u, 0xA5000u, \
    0xA7000u, 0xA9000u, 0xAB000u, 0xAD000u, 0xAF000u, 0xB1000u, 0xB3000u, 0xB5000u }

/* 97-byte v2 prefix at byte offset 0 + 24 + 8 + 8 = 137 bytes, alignment 1. */
typedef struct {
    int8_t v[PARAMS][4];          /* offset 0: 76 B, exact v2 */
    int8_t g[GLOBALS];            /* offset 76: 21 B, exact v2 (four cutoff routes unchanged) */
    int8_t msrc[V3_MOD_DESTS][4];     /* offset 97: 12 B */
    int8_t mdepth[V3_MOD_DESTS][4];   /* offset 109: 12 B */
    int8_t fx[V3_FX_PARAMS];          /* offset 121: 8 B */
    char name[V3_NAME_LEN];           /* offset 129: 8 B space-padded printable ASCII */
} PatchV3;

typedef struct {
    uint32_t magic;   /* V3_GROUP_MAGIC */
    uint16_t version; /* V3_FORMAT_VERSION */
    uint16_t group;   /* logical group 0..7 */
    uint32_t set;     /* physical set 0 or 1 */
    uint32_t gen;     /* content generation 1..0xFFFFFFFE */
} GroupHdr;           /* 16 B */

typedef struct {
    GroupHdr h;
    PatchV3 p[V3_GROUP_SLOTS];
} GroupObj;           /* 2208 B (<= PLAT_STORE_MAX 3840) */

typedef struct {
    uint32_t version;     /* V3_BANK_VERSION_V3 */
    uint32_t bytes;       /* sizeof(ManifestV3) = 52 */
    uint32_t active_set;  /* 0 or 1 */
    uint32_t gen;         /* manifest commit generation 1..0xFFFFFFFE */
    uint8_t extcc[4];     /* offset 16: global X1..X4 CC numbers, 0..119 */
    uint32_t group_gen[V3_GROUPS]; /* offset 20: expected gen of each logical group */
} ManifestV3;             /* 52 B, alignment 4, no padding */

typedef struct {
    PatchV3 patch;
    uint8_t extcc[4];
} SnapshotV3;

_Static_assert(PARAMS * 4 + GLOBALS == 97, "v2 prefix is 97 bytes");
_Static_assert(offsetof(PatchV3, v) == 0, "PatchV3 v at 0");
_Static_assert(offsetof(PatchV3, g) == 76, "PatchV3 g at 76");
_Static_assert(offsetof(PatchV3, msrc) == 97, "PatchV3 msrc at 97");
_Static_assert(offsetof(PatchV3, mdepth) == 109, "PatchV3 mdepth at 109");
_Static_assert(offsetof(PatchV3, fx) == 121, "PatchV3 fx at 121");
_Static_assert(offsetof(PatchV3, name) == 129, "PatchV3 name at 129");
_Static_assert(sizeof(PatchV3) == 137, "PatchV3 is 137 bytes");
_Static_assert(sizeof(GroupHdr) == 16, "GroupHdr is 16 bytes");
_Static_assert(offsetof(GroupObj, p) == 16, "GroupObj patches at 16");
_Static_assert(sizeof(GroupObj) == 2208, "GroupObj is 2208 bytes");
_Static_assert(sizeof(GroupObj) <= PLAT_STORE_MAX, "GroupObj fits one store object");
_Static_assert(offsetof(ManifestV3, extcc) == 16, "ManifestV3 extcc at 16");
_Static_assert(offsetof(ManifestV3, group_gen) == 20, "ManifestV3 group_gen at 20");
_Static_assert(sizeof(ManifestV3) == 52, "ManifestV3 is 52 bytes");
_Static_assert(sizeof(SnapshotV3) == 141, "SnapshotV3 is 141 bytes");
_Static_assert(V3_PRESETS == V3_GROUPS * V3_GROUP_SLOTS, "8 groups of 16 = 128 presets");
_Static_assert(V3_OBJ_GRP_BASE + 2 * V3_GROUPS == V3_OBJ_NOBJ, "object enum count matches");

/* RAM state: 17,780 B total, no implicit padding.
 * group_gen[g] is the unique content tag of RAM group[g].p; gen_alloc is the next unused tag
 * (manifest gen is committed as this watermark: every group_gen[g] < manifest gen). */
typedef struct {
    GroupObj group[V3_GROUPS];       /* 0: 17,664 B (128 presets + 8 group headers) */
    uint32_t manifest_gen;          /* 17664: last committed manifest gen watermark (0 before first v3 SAVE) */
    uint32_t gen_alloc;             /* 17668: next unused content tag */
    uint32_t group_gen[V3_GROUPS];  /* 17672: RAM content tag per logical group */
    uint32_t flash_gen[2][V3_GROUPS];/* 17704: known gen on flash for (set, group); 0 = unknown */
    uint8_t extcc[4];               /* 17768: working bank-wide CC map */
    uint8_t active_set;             /* 17772: set the RAM bank was loaded from / last committed to */
    uint8_t dirty;                  /* 17773: user edits not yet saved */
    uint8_t migrated;               /* 17774: v1/v2 migrated in RAM, needs explicit SAVE */
    uint8_t degraded;               /* 17775: one or more v3 groups failed validation at load */
    uint32_t group_dirty;           /* 17776: bitmask of logical groups to write on next SAVE */
} V3Bank;

_Static_assert(offsetof(V3Bank, manifest_gen) == 17664, "V3Bank manifest_gen offset");
_Static_assert(offsetof(V3Bank, gen_alloc) == 17668, "V3Bank gen_alloc offset");
_Static_assert(offsetof(V3Bank, group_gen) == 17672, "V3Bank group_gen offset");
_Static_assert(offsetof(V3Bank, flash_gen) == 17704, "V3Bank flash_gen offset");
_Static_assert(offsetof(V3Bank, extcc) == 17768, "V3Bank extcc offset");
_Static_assert(offsetof(V3Bank, group_dirty) == 17776, "V3Bank group_dirty offset");
_Static_assert(sizeof(V3Bank) == 17780, "V3Bank is 17780 bytes");

/* Store IO matches plat_store_* signatures. */
typedef struct {
    int (*load)(uint32_t obj, void *dst, uint32_t max);
    int (*size)(uint32_t obj);
    int (*head)(uint32_t obj, void *dst, uint32_t n);
    int (*save)(uint32_t obj, const void *src, uint32_t len);
} V3StoreIO;

static inline uint32_t v3_obj_for(uint32_t set, uint32_t g)
{
    return V3_OBJ_GRP_BASE + 8u * (set & 1u) + (g & 7u);
}

static inline int v3_gen_ok(uint32_t g)
{
    return g >= 1u && g <= 0xFFFFFFFEu;
}

/* Control sources only: OFF, E1..E4, L1..L4, VEL, KEY, X1..X4 (no O1..O4). */
static inline int v3_control_source(int s)
{
    return s == NONE || (s >= E1 && s <= X4);
}

static inline int v3_extcc_valid(const uint8_t extcc[4])
{
    for (int i = 0; i < 4; i++)
        if (extcc[i] > 119u)
            return 0;
    return 1;
}

static inline int8_t v3_mdepth_limit(int r)
{
    return r == V3_MOD_RATIO ? 24 : 100;
}

static inline int v3_name_valid(const char name[V3_NAME_LEN])
{
    for (int i = 0; i < (int)V3_NAME_LEN; i++) {
        unsigned char c = (unsigned char)name[i];
        if (c < 0x20u || c > 0x7Eu)
            return 0;
    }
    return 1;
}

/* Field-by-field v2 domain check (identical to engine.c patch_valid, no aliasing cast). */
static inline int v3_v2_fields_valid(const int8_t *v_flat, const int8_t *g)
{
    const int8_t *vp = v_flat;
    for (int j = 0; j < PARAMS; j++)
        for (int i = 0; i < 4; i++) {
            int x = vp[j * 4 + i];
            if (x < minimum[j] || x > maximum[j])
                return 0;
            if (j == PM_MOD_SRC && !v3_control_source(x))
                return 0;
        }
    for (int j = 0; j < GLOBALS; j++) {
        int x = g[j];
        if (x < gminimum[j] || x > gmaximum[j])
            return 0;
        if (j >= CUT1_SRC && j <= CUT4_SRC && !v3_control_source(x))
            return 0;
    }
    return 1;
}

static inline int v3_patch_valid(const PatchV3 *p)
{
    if (!v3_v2_fields_valid(&p->v[0][0], p->g))
        return 0;
    for (int r = 0; r < (int)V3_MOD_DESTS; r++) {
        int lim = v3_mdepth_limit(r);
        for (int i = 0; i < 4; i++) {
            if (!v3_control_source(p->msrc[r][i]))
                return 0;
            if (p->mdepth[r][i] < -lim || p->mdepth[r][i] > lim)
                return 0;
        }
    }
    for (int k = 0; k < (int)V3_FX_PARAMS; k++)
        if (p->fx[k] < 0 || p->fx[k] > 100)
            return 0;
    return v3_name_valid(p->name);
}

/* 8-byte space-padded name from a NUL-terminated ASCII label (caller keeps <= 8 printable chars). */
static inline void v3_set_name(PatchV3 *p, const char *label)
{
    int done = (label == 0);
    for (int i = 0; i < (int)V3_NAME_LEN; i++) {
        char c = ' ';
        if (!done) {
            char lc = label[i];
            if (lc == '\0')
                done = 1; /* never read label[i] past its NUL terminator */
            else
                c = lc;
        }
        p->name[i] = (c >= 0x20 && c <= 0x7E) ? c : ' ';
    }
}

static inline void v3_fx_defaults(int8_t fx[V3_FX_PARAMS])
{
    static const int8_t d[V3_FX_PARAMS] = {20, 25, 50, 0, 50, 40, 50, 0};
    v3_memcpy(fx, d, V3_FX_PARAMS);
}

static inline void v3_v3_neutral_fields(PatchV3 *p, const char *name)
{
    v3_memset(p->msrc, 0, sizeof p->msrc);
    v3_memset(p->mdepth, 0, sizeof p->mdepth);
    v3_fx_defaults(p->fx);
    v3_set_name(p, name);
}

static inline void v3_patch_from_v2(PatchV3 *out, const Patch *in, const char *name)
{
    PatchV3 tmp;
    v3_memcpy(&tmp.v[0][0], in->v, sizeof in->v);
    v3_memcpy(tmp.g, in->g, sizeof in->g);
    v3_v3_neutral_fields(&tmp, name);
    *out = tmp;
}

static inline void v3_patch_from_v1(PatchV3 *out, const PatchV1 *in, const char *name)
{
    Patch p;
    patch_defaults(&p);
    v3_memcpy(p.v, in->v, sizeof in->v);
    v3_patch_from_v2(out, &p, name);
}

/* Playable neutral INIT patch: 1 operator sine-like start, filter off, all new routes OFF, FX mixes 0. */
static inline void v3_init_patch(PatchV3 *out)
{
    Patch p;
    patch_defaults(&p);
    p.v[MIX][0] = 76;
    for (int i = 0; i < 4; i++)
        p.v[RATIO][i] = 3; /* ratio index 3 = 1.00 */
    p.v[SUSTAIN][0] = 100;
    v3_patch_from_v2(out, &p, "INIT");
}

static inline void v3_group_fill_init(GroupObj *g, uint32_t set, uint32_t idx, uint32_t gen)
{
    g->h = (GroupHdr){V3_GROUP_MAGIC, (uint16_t)V3_FORMAT_VERSION, (uint16_t)idx, set, gen};
    for (int k = 0; k < (int)V3_GROUP_SLOTS; k++)
        v3_init_patch(&g->p[k]);
}

static inline void v3_group_fill_factory_or_init(GroupObj *g, uint32_t set, uint32_t idx, uint32_t gen)
{
    g->h = (GroupHdr){V3_GROUP_MAGIC, (uint16_t)V3_FORMAT_VERSION, (uint16_t)idx, set, gen};
    for (int k = 0; k < (int)V3_GROUP_SLOTS; k++) {
        uint32_t slot = idx * V3_GROUP_SLOTS + (uint32_t)k;
        if (slot < 4u) {
            Patch f;
            static const char *const names[4] = {"GLASS", "FLINT", "MIST", "SINE"};
            factory(&f, (int)slot);
            v3_patch_from_v2(&g->p[k], &f, names[slot]);
        } else {
            v3_init_patch(&g->p[k]);
        }
    }
}

static inline int v3_group_hdr_valid(const GroupHdr *h, uint32_t expected_group, uint32_t expected_set)
{
    return h->magic == V3_GROUP_MAGIC && h->version == V3_FORMAT_VERSION &&
           expected_group < V3_GROUPS && expected_set < V3_SETS &&
           h->group == expected_group && h->set == expected_set && v3_gen_ok(h->gen);
}

static inline int v3_group_obj_valid(const GroupObj *g, uint32_t expected_group, uint32_t expected_set)
{
    if (!v3_group_hdr_valid(&g->h, expected_group, expected_set))
        return 0;
    for (int k = 0; k < (int)V3_GROUP_SLOTS; k++)
        if (!v3_patch_valid(&g->p[k]))
            return 0;
    return 1;
}

static inline int v3_manifest_valid(const ManifestV3 *m)
{
    if (m->version != V3_BANK_VERSION_V3 || m->bytes != sizeof(ManifestV3) ||
        m->active_set >= V3_SETS || !v3_gen_ok(m->gen) || !v3_extcc_valid(m->extcc))
        return 0;
    for (int g = 0; g < (int)V3_GROUPS; g++)
        if (!v3_gen_ok(m->group_gen[g]) || m->group_gen[g] >= m->gen)
            return 0;
    return 1;
}

static inline int v3_bank_ram_valid(const V3Bank *b)
{
    if (b->active_set >= V3_SETS || !v3_extcc_valid(b->extcc))
        return 0;
    for (uint32_t g = 0; g < V3_GROUPS; g++) {
        const GroupObj *go = &b->group[g];
        if (go->h.magic != V3_GROUP_MAGIC || go->h.version != V3_FORMAT_VERSION ||
            go->h.group != g || go->h.set != b->active_set ||
            go->h.gen != b->group_gen[g] || !v3_gen_ok(go->h.gen))
            return 0;
        for (int k = 0; k < (int)V3_GROUP_SLOTS; k++)
            if (!v3_patch_valid(&go->p[k]))
                return 0;
    }
    return 1;
}

/* Pairwise non-overlap + historical placement checker. build.py store_errors checks only
 * that each pair sits in an allowed window, not pairwise overlap; this fills that gap. */
static inline int v3_store_map_valid(const uint32_t map[V3_OBJ_NOBJ])
{
    if (map[V3_OBJ_BANK] != 0xFC000u || map[V3_OBJ_PANEL] != 0xDC000u || map[V3_OBJ_BLE] != 0xDE000u)
        return 0;
    for (uint32_t i = 0; i < V3_OBJ_NOBJ; i++) {
        uint32_t at = map[i];
        if ((at & 0xFFFu) != 0)
            return 0;
        uint32_t lo = at, hi = at + 0x2000u;
        int in_region = (lo >= 0x97000u && hi <= 0xE0000u) ||
                        (lo >= 0xFC000u && hi <= 0xFF000u) ||
                        (lo >= 0xE5000u && hi <= 0xE7000u);
        if (!in_region)
            return 0;
        for (uint32_t j = 0; j < i; j++)
            if (lo < map[j] + 0x2000u && map[j] < hi)
                return 0;
    }
    /* Concrete proposal: all new group pairs packed strictly below OBJ_PANEL (0xDC000). */
    for (uint32_t obj = V3_OBJ_GRP_BASE; obj < V3_OBJ_NOBJ; obj++)
        if (map[obj] < 0x97000u || map[obj] + 0x2000u > 0xDC000u)
            return 0;
    return 1;
}

/* Fresh unique content tag (never 0, never 0xFFFFFFFF). Wrap is unreachable in practice;
 * handled safely by reseeding tags and invalidating flash_gen cache. */
static inline uint32_t v3_alloc_tag(V3Bank *b)
{
    if (b->gen_alloc < 1u || b->gen_alloc >= 0xFFFFFFFEu) {
        b->gen_alloc = 9u;
        for (uint32_t g = 0; g < V3_GROUPS; g++) {
            b->group_gen[g] = g + 1u;
            b->group[g].h.gen = g + 1u;
        }
        for (int s = 0; s < 2; s++)
            for (uint32_t g = 0; g < V3_GROUPS; g++)
                b->flash_gen[s][g] = 0;
    }
    uint32_t t = b->gen_alloc++;
    return t;
}

/* Mark one logical group changed in RAM (call after any preset/name/fx edit in that group).
 * Assigns a fresh content tag. Does not write flash. */
static inline void v3_bank_touch_group(V3Bank *b, uint32_t g)
{
    if (g < V3_GROUPS) {
        uint32_t t = v3_alloc_tag(b);
        b->group_gen[g] = t;
        b->group[g].h.gen = t;
        b->group_dirty |= 1u << g;
        b->dirty = 1;
    }
}

static inline void v3_bank_touch_cc(V3Bank *b)
{
    b->dirty = 1; /* extcc travels in ManifestV3; no group rewrite needed */
}

/* Load bank from native store. NEVER writes to flash, including migration and corrupt fallback.
 * Returns 3 = native v3 manifest loaded (see b->degraded), 1 = v2 migrated, 2 = v1 migrated,
 * 0 = factory/INIT defaults in RAM. Returns -1 only on malformed internal argument. */
static inline int v3_bank_load(V3Bank *b, const V3StoreIO *io)
{
    if (!b || !io || !io->load || !io->size || !io->head)
        return -1;
    v3_memset(b, 0, sizeof *b);
    const uint8_t defcc[4] = BANK_CC_DEFAULT;

    int sz = io->size(V3_OBJ_BANK);
    if (sz == (int)sizeof(ManifestV3)) {
        ManifestV3 m;
        v3_memset(&m, 0, sizeof m);
        if (io->load(V3_OBJ_BANK, &m, sizeof m) == (int)sizeof m && v3_manifest_valid(&m)) {
            b->active_set = (uint8_t)m.active_set;
            b->manifest_gen = m.gen;
            b->gen_alloc = m.gen;
            v3_memcpy(b->extcc, m.extcc, 4);
            v3_memcpy(b->group_gen, m.group_gen, sizeof m.group_gen);
            for (uint32_t g = 0; g < V3_GROUPS; g++) {
                uint32_t obj = v3_obj_for(m.active_set, g);
                GroupObj tmp;
                int ok = io->size(obj) == (int)sizeof(GroupObj) &&
                         io->load(obj, &tmp, sizeof tmp) == (int)sizeof tmp &&
                         v3_group_obj_valid(&tmp, g, m.active_set) && tmp.h.gen == m.group_gen[g];
                if (ok) {
                    b->group[g] = tmp;
                    b->flash_gen[m.active_set][g] = tmp.h.gen;
                } else {
                    uint32_t fresh = v3_alloc_tag(b);
                    v3_group_fill_init(&b->group[g], m.active_set, g, fresh);
                    b->group_gen[g] = fresh;
                    b->degraded = 1;
                    b->dirty = 1;
                    b->group_dirty |= 1u << g;
                }
            }
            /* Inactive set's on-flash gens are unknown: never skipped on its next SAVE. */
            for (uint32_t g = 0; g < V3_GROUPS; g++)
                b->flash_gen[1u - m.active_set][g] = 0;
            return 3;
        }
    } else if (sz == (int)sizeof(Bank) || sz == (int)sizeof(BankV1)) {
        uint8_t raw[sizeof(Bank)]; /* 396 B stack, load-time main loop only */
        Bank v2;
        v3_memset(&v2, 0, sizeof v2);
        if (io->load(V3_OBJ_BANK, raw, sizeof raw) == sz) {
            int kind = bank_decode(&v2, raw, (uint32_t)sz);
            if (kind == 1 || kind == 2) {
                static const char *const names[4] = {"GLASS", "FLINT", "MIST", "SINE"};
                for (uint32_t g = 0; g < V3_GROUPS; g++) {
                    v3_group_fill_factory_or_init(&b->group[g], 0, g, g + 1u);
                    for (int k = 0; k < (int)V3_GROUP_SLOTS; k++) {
                        uint32_t slot = g * V3_GROUP_SLOTS + (uint32_t)k;
                        if (slot < 4u)
                            v3_patch_from_v2(&b->group[g].p[k], &v2.slot[slot], names[slot]);
                        else
                            v3_init_patch(&b->group[g].p[k]);
                    }
                }
                v3_memcpy(b->extcc, v2.extcc, 4);
                if (!v3_extcc_valid(b->extcc))
                    v3_memcpy(b->extcc, defcc, 4);
                b->active_set = 0;
                b->manifest_gen = 0;
                b->gen_alloc = 9;
                for (uint32_t g = 0; g < V3_GROUPS; g++)
                    b->group_gen[g] = g + 1u;
                b->migrated = 1;
                b->dirty = 0;
                b->group_dirty = 0xFFu;
                return kind;
            }
        }
    }

    /* Empty, unreadable, wrong-size or domain-invalid bank: defaults in RAM, zero flash writes. */
    for (uint32_t g = 0; g < V3_GROUPS; g++)
        v3_group_fill_factory_or_init(&b->group[g], 0, g, g + 1u);
    v3_memcpy(b->extcc, defcc, 4);
    b->active_set = 0;
    b->manifest_gen = 0;
    b->gen_alloc = 9;
    for (uint32_t g = 0; g < V3_GROUPS; g++)
        b->group_gen[g] = g + 1u;
    b->group_dirty = 0xFFu;
    return 0;
}

/* Optional boot-time cache refresh for inactive set headers (not needed for correctness:
 * unknown flash_gen entries are simply written on the next SAVE). Reads headers only, never writes. */
static inline void v3_bank_scan_inactive_heads(V3Bank *b, const V3StoreIO *io)
{
    uint32_t other = 1u - b->active_set;
    if (!io->head || !io->size)
        return;
    for (uint32_t g = 0; g < V3_GROUPS; g++) {
        uint32_t obj = v3_obj_for(other, g);
        GroupHdr h;
        b->flash_gen[other][g] = 0;
        if (io->size(obj) == (int)sizeof(GroupObj) &&
            io->head(obj, &h, sizeof h) == (int)sizeof h &&
            v3_group_hdr_valid(&h, g, other))
            b->flash_gen[other][g] = h.gen;
    }
}

/* Explicit SAVE only (call from main loop, never from audio IRQ). Two-set ping-pong:
 * writes only needed groups of the INACTIVE set, then commits ManifestV3 (active_set, extcc,
 * group_gen) in OBJ_BANK last. Returns 1 saved, 0 clean nothing-to-save, -1 group save failed,
 * -2 manifest save failed, -3 invalid RAM state refused. */
static inline int v3_bank_save(V3Bank *b, const V3StoreIO *io)
{
    if (!b || !io || !io->save)
        return -3;
    if (!b->dirty && !b->migrated)
        return 0;
    if (!v3_bank_ram_valid(b) || !v3_extcc_valid(b->extcc))
        return -3;

    uint32_t target = 1u - b->active_set;
    int need_reseed = (b->gen_alloc < 1u || b->gen_alloc >= 0xFFFFFFFEu);
    for (uint32_t g = 0; !need_reseed && g < V3_GROUPS; g++)
        if (!v3_gen_ok(b->group_gen[g]) || b->group_gen[g] >= b->gen_alloc)
            need_reseed = 1;
    if (need_reseed) {
        b->gen_alloc = 9u;
        for (uint32_t k = 0; k < V3_GROUPS; k++) {
            b->group_gen[k] = k + 1u;
            b->group[k].h.gen = k + 1u;
            b->group_dirty |= 1u << k;
        }
        for (int st = 0; st < 2; st++)
            for (uint32_t k = 0; k < V3_GROUPS; k++)
                b->flash_gen[st][k] = 0;
    }
    uint32_t manifest_watermark = b->gen_alloc;

    for (uint32_t g = 0; g < V3_GROUPS; g++) {
        int dirty_g = ((b->group_dirty & (1u << g)) != 0) || b->migrated ||
                      b->flash_gen[target][g] == 0 || b->flash_gen[target][g] != b->group_gen[g];
        if (!dirty_g)
            continue; /* target set's flash group already holds this exact content tag */
        b->group[g].h = (GroupHdr){V3_GROUP_MAGIC, (uint16_t)V3_FORMAT_VERSION, (uint16_t)g, target, b->group_gen[g]};
        uint32_t obj = v3_obj_for(target, g);
        int rc = io->save(obj, &b->group[g], sizeof(GroupObj));
        if (rc != 0) {
            for (uint32_t k = 0; k < V3_GROUPS; k++) {
                b->group[k].h.set = b->active_set;
                b->group[k].h.gen = b->group_gen[k];
            }
            return -1;
        }
        b->flash_gen[target][g] = b->group_gen[g];
    }

    ManifestV3 m;
    v3_memset(&m, 0, sizeof m);
    m.version = V3_BANK_VERSION_V3;
    m.bytes = sizeof(ManifestV3);
    m.active_set = target;
    m.gen = manifest_watermark;
    v3_memcpy(m.extcc, b->extcc, 4);
    v3_memcpy(m.group_gen, b->group_gen, sizeof m.group_gen);
    if (!v3_manifest_valid(&m))
        return -3;
    if (io->save(V3_OBJ_BANK, &m, sizeof m) != 0) {
        for (uint32_t k = 0; k < V3_GROUPS; k++) {
            b->group[k].h.set = b->active_set;
            b->group[k].h.gen = b->group_gen[k];
        }
        return -2;
    }

    /* Commit point reached and verified by store: flip RAM view. */
    b->active_set = (uint8_t)target;
    b->manifest_gen = manifest_watermark;
    for (uint32_t k = 0; k < V3_GROUPS; k++) {
        b->group[k].h.set = target;
        b->group[k].h.gen = b->group_gen[k];
    }
    b->group_dirty = 0;
    b->dirty = 0;
    b->migrated = 0;
    b->degraded = 0;
    return 1;
}
