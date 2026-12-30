/* PRISME 03 P2.1 — production v4 bank model, v1/v2/v3 migration and transactional store tests.
 *
 * Exercises the PRODUCTION functions in prisme/engine.c (bank_v4_load_io, bank_v4_save_io,
 * bank_v4_touch_group, bank_v4_touch_cc, patch_v4_valid, factory_v4, patch_v4_defaults,
 * patch_v4_from_v3, engine_init_v4, engine_set_v4, plus legacy patch_v3_* used by v3 decode)
 * and the PRODUCTION APP_STORE_MAP / OBJ_* identifiers from prisme/app.h against the
 * UNMODIFIED fm1-base device/storage.c (A/B pairs, seq selection, commit header last,
 * readback CRC) on a simulated 1 MiB SPI NOR with erase-before-write, <=256 B page-boundary
 * enforcement, FL_STORE_OK windows, power-cut and write-error injection.
 *
 * Built by `make test` (target `bank3`):
 *   cc -std=c99 -DPLAT_HOST -O2 -ffp-contract=off -Wall -Wextra -Werror \
 *      -Iprisme -I.upstream/fm1-base/include -I.upstream/fm1-base/device \
 *      tests/bank3.c -lm -o <out>
 */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "engine.c" /* prisme/engine.c (pulls prisme/app.h -> production APP_STORE_MAP and OBJ_*) */

/* Simulated 1 MiB SPI NOR flash hooks for device/storage.c. */
static uint8_t nor[0x100000];
static uint8_t nor_snap[0x100000];
static long flash_ops, erase_ops, prog_ops;
static long cut_at = 0, fail_at = 0;
static int cut_reached = 0;

static int store_range_ok(uint32_t off, uint32_t n)
{
    return (off >= 0x97000u && off <= 0xE0000u && n <= 0xE0000u - off) ||
           (off >= 0xFC000u && off <= 0xFF000u && n <= 0xFF000u - off) ||
           (off >= 0xE5000u && off <= 0xE7000u && n <= 0xE7000u - off);
}

static int st_read(uint32_t off, void *dst, uint32_t n)
{
    if (off > sizeof(nor) || n > sizeof(nor) - off)
        return -1;
    memcpy(dst, nor + off, n);
    return 0;
}

static int st_erase(uint32_t off)
{
    if ((off & 0xFFFu) || !store_range_ok(off, 0x1000u))
        return -8;
    long opn = ++flash_ops;
    erase_ops++;
    if (cut_at > 0) {
        if (opn > cut_at)
            return 0; /* power off: commands after the cut never reach the chip */
        if (opn == cut_at) {
            memset(nor + off, 0xFF, 2048u); /* half-erased sector (fm1-emu spiflash model) */
            cut_reached = 1;
            return 0;
        }
    }
    if (fail_at > 0 && opn == fail_at)
        return -9; /* I/O error returned to storage.c, power stays on */
    memset(nor + off, 0xFF, 4096u);
    return 0;
}

static int st_prog(uint32_t off, const void *src, uint32_t n)
{
    if (n > 256u || (off & 0xFFu) + n > 256u || !store_range_ok(off, n))
        return -8; /* page wrap or outside FL_STORE_OK: storage.c must never do this */
    const uint8_t *s = (const uint8_t *)src;
    long opn = ++flash_ops;
    prog_ops++;
    if (cut_at > 0) {
        if (opn > cut_at)
            return 0;
        if (opn == cut_at) {
            uint32_t half = n / 2u;
            for (uint32_t i = 0; i < half; i++)
                nor[off + i] &= s[i];
            cut_reached = 1;
            return 0;
        }
    }
    if (fail_at > 0 && opn == fail_at)
        return -9;
    for (uint32_t i = 0; i < n; i++)
        nor[off + i] &= s[i];
    return 0;
}

#if defined(__clang__) || defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#endif
#include "storage.c" /* unmodified .upstream/fm1-base/device/storage.c, production APP_STORE_MAP */
#if defined(__clang__) || defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

static const BankStoreIO IO_REAL = {st_load, st_size, st_load_head, st_save};
static uint32_t saved_objs_log[32];
static int n_saved_objs;
static int wrap_save(uint32_t obj, const void *src, uint32_t len)
{
    if (n_saved_objs < 32)
        saved_objs_log[n_saved_objs] = obj;
    n_saved_objs++;
    return st_save(obj, src, len);
}
static const BankStoreIO IO_LOG = {st_load, st_size, st_load_head, wrap_save};

static const uint32_t map_prod[OBJ_NOBJ] = APP_STORE_MAP;

static long checks = 0, failures = 0;
static void check_impl(int ok, const char *what, int line)
{
    checks++;
    if (!ok) {
        if (failures < 60)
            printf("FAIL: %s (line %d)\n", what, line);
        failures++;
    }
}
#define check(ok, what) check_impl((ok), (what), __LINE__)

static void expect_saved_objs(const uint32_t *exp, int n, const char *what)
{
    int ok = (n_saved_objs == n);
    for (int i = 0; ok && i < n; i++)
        if (saved_objs_log[i] != exp[i])
            ok = 0;
    check(ok, what);
}

static void reset_flash_counters(void)
{
    flash_ops = erase_ops = prog_ops = 0;
    cut_at = fail_at = 0;
    cut_reached = 0;
}

static void seed_obj(uint32_t obj, const void *payload, uint32_t len)
{
    check(st_save(obj, payload, len) == 0, "fixture st_save ok");
}

/* Fresh power-on boot: poison storage.c's static bounce/staging st_buf and check zero flash writes. */
static int boot_load(BankV4 *b, int *no_write_ok)
{
    memcpy(nor_snap, nor, sizeof nor);
    memset(st_buf, 0xA5, sizeof st_buf);
    long ops_before = flash_ops;
    int kind = bank_v4_load_io(b, &IO_REAL);
    if (no_write_ok)
        *no_write_ok = (memcmp(nor, nor_snap, sizeof nor) == 0) && (flash_ops == ops_before);
    return kind;
}

static int user_bank_equal(const BankV4 *a, const BankV4 *b)
{
    if (memcmp(a->extcc, b->extcc, 4) != 0)
        return 0;
    for (uint32_t g = 0; g < BANK_GROUPS; g++)
        if (memcmp(a->group[g].p, b->group[g].p, sizeof a->group[g].p) != 0)
            return 0;
    return 1;
}

static int mdepth_lim(int r) { return r == MSRC_RATIO ? 24 : 100; }
static int ctrl_src(int s) { return s == NONE || (s >= E1 && s <= X4); }

static void pattern_patch3(PatchV3 *p, uint32_t seed)
{
    Patch base;
    patch_defaults(&base);
    base.v[INDEX][0] = (int8_t)((int)(seed % 161u) - 80);
    base.v[MIX][0] = (int8_t)(20 + (seed % 81u));
    base.v[MIX][1] = (int8_t)(seed % 60u);
    base.v[RATIO][0] = (int8_t)(seed % 19u);
    base.v[FINE][0] = (int8_t)((int)(seed % 199u) - 99);
    base.v[PM_MOD_SRC][0] = VEL;
    base.v[PM_MOD][0] = (int8_t)((int)(seed % 201u) - 100);
    base.g[FILTER_ON] = (int8_t)(seed & 1u);
    base.g[FILTER_MODEL] = (int8_t)((seed >> 1) & 1u);
    base.g[CUTOFF] = (int8_t)(seed % 101u);
    base.g[CUT1_SRC] = KEY;
    base.g[CUT1_DEPTH] = (int8_t)((int)(seed % 201u) - 100);
    memcpy(&p->v[0][0], base.v, sizeof base.v);
    memcpy(p->g, base.g, sizeof base.g);

    static const int8_t ctrl[] = {NONE, E1, E2, E3, E4, L1, L2, L3, L4, VEL, KEY, X1, X2, X3, X4};
    for (int r = 0; r < MSRC_ROWS; r++) {
        int lim = mdepth_lim(r);
        for (int i = 0; i < 4; i++) {
            uint32_t s = seed * 2654435761u + (uint32_t)(r * 977 + i * 131);
            p->msrc[r][i] = ctrl[(s >> 5) % 15u];
            p->mdepth[r][i] = (int8_t)((int)((s >> 11) % (uint32_t)(2 * lim + 1)) - lim);
        }
    }
    for (int k = 0; k < FX_PARAMS; k++)
        p->fx[k] = (int8_t)((seed * 17u + (uint32_t)k * 29u) % 101u);
    static const char abc[] = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";
    for (int i = 0; i < 8; i++)
        p->name[i] = abc[(seed + (uint32_t)i * 11u) % (sizeof(abc) - 1u)];
    if (!patch_v3_valid(p)) {
        printf("internal error: pattern_patch3 invalid seed=%u\n", seed);
        abort();
    }
}

static void pattern_patch(PatchV4 *p, uint32_t seed)
{
    PatchV3 p3;
    pattern_patch3(&p3, seed);
    memcpy(p, &p3, sizeof p3);
    static const int8_t lsrc[] = {NONE, E1, E2, E3, E4, L1, L2, L3, L4, VEL, KEY, X1, X2, X3, X4};
    for (int i = 0; i < 4; i++) {
        uint32_t s = seed * 2246822519u + (uint32_t)(i * 7919u + 13u);
        p->env_vel[i] = (int8_t)((int)((s >> 4) % 201u) - 100);
        p->env_key[i] = (int8_t)((int)((s >> 13) % 201u) - 100);
        p->lfo_rsrc[i] = lsrc[(s >> 21) % 15u];
        p->lfo_rdepth[i] = (int8_t)((int)((s >> 7) % 201u) - 100);
    }
    p->amp_vel = (int8_t)((seed * 31u + 7u) % 101u);
    if (!patch_v4_valid(p)) {
        printf("internal error: pattern_patch invalid seed=%u\n", seed);
        abort();
    }
}

static int patch4_v3_prefix_equal(const PatchV4 *p4, const PatchV3 *p3)
{
    return memcmp(p4, p3, sizeof(PatchV3)) == 0;
}

static int patch4_v4_fields_neutral(const PatchV4 *p4)
{
    for (int i = 0; i < 4; i++) {
        if (p4->env_vel[i] != 0 || p4->env_key[i] != 0 || p4->lfo_rsrc[i] != NONE || p4->lfo_rdepth[i] != 0)
            return 0;
    }
    return p4->amp_vel == 100;
}

/* Apply deterministic S1 edits onto any base bank (idempotent relative to a given S0). */
static void apply_target_edit(BankV4 *dst, const BankV4 *target_user)
{
    for (uint32_t g = 0; g < BANK_GROUPS; g++) {
        int changed = memcmp(dst->group[g].p, target_user->group[g].p, sizeof dst->group[g].p) != 0;
        memcpy(dst->group[g].p, target_user->group[g].p, sizeof dst->group[g].p);
        if (changed)
            bank_v4_touch_group(dst, g);
    }
    int same_cc = memcmp(dst->extcc, target_user->extcc, 4) == 0;
    memcpy(dst->extcc, target_user->extcc, 4);
    if (!same_cc)
        bank_v4_touch_cc(dst);
    if (dst->dirty == 0 && !same_cc)
        dst->dirty = 1;
}

static int is_store_object_sector(uint32_t base)
{
    for (uint32_t obj = 0; obj < OBJ_NOBJ; obj++)
        if (obj != OBJ_PANEL && (base == map_prod[obj] || base == map_prod[obj] + 0x1000u))
            return 1;
    return 0;
}

static int non_group_sectors_untouched(const uint8_t *before, const uint8_t *after)
{
    /* Also check OBJ_PANEL (calibration) and OBJ_BLE sectors explicitly even though OBJ_PANEL is an object. */
    for (uint32_t s = 0; s < 0x100000u; s += 0x1000u)
        if (s == map_prod[OBJ_PANEL] || s == map_prod[OBJ_PANEL] + 0x1000u ||
            s == map_prod[OBJ_BLE] || s == map_prod[OBJ_BLE] + 0x1000u) {
            if (memcmp(before + s, after + s, 0x1000u) != 0)
                return 0;
        } else if (!is_store_object_sector(s) && memcmp(before + s, after + s, 0x1000u) != 0) {
            return 0;
        }
    return 1;
}

static int map_pairwise_valid(const uint32_t map[OBJ_NOBJ])
{
    if (map[OBJ_BANK] != 0xFC000u || map[OBJ_PANEL] != 0xDC000u || map[OBJ_BLE] != 0xDE000u)
        return 0;
    for (uint32_t i = 0; i < OBJ_NOBJ; i++) {
        uint32_t at = map[i];
        if ((at & 0xFFFu) || at + 0x2000u > 0x100000u)
            return 0;
        if (!store_range_ok(at, 0x2000u))
            return 0;
        /* PRISME policy: packed group pairs below 0xDC000, OBJ_BANK in FL_GLOB */
        if (i >= OBJ_GRP0 && i <= OBJ_GRP15 && !(at >= 0x97000u && at + 0x2000u <= 0xDC000u))
            return 0;
        for (uint32_t j = i + 1; j < OBJ_NOBJ; j++) {
            uint32_t b0 = map[j], b1 = map[j] + 0x2000u;
            if (at < b1 && b0 < at + 0x2000u)
                return 0;
        }
    }
    return 1;
}

/* Independent field oracles (not calling patch_v3_valid/patch_v4_valid). */
static int oracle_patch3_valid(const PatchV3 *p)
{
    for (int j = 0; j < PARAMS; j++)
        for (int i = 0; i < 4; i++) {
            int x = p->v[j][i];
            if (x < minimum[j] || x > maximum[j])
                return 0;
            if (j == PM_MOD_SRC && !ctrl_src(x))
                return 0;
        }
    for (int j = 0; j < GLOBALS; j++) {
        int x = p->g[j];
        if (x < gminimum[j] || x > gmaximum[j])
            return 0;
        if (j >= CUT1_SRC && j <= CUT4_SRC && !ctrl_src(x))
            return 0;
    }
    for (int r = 0; r < MSRC_ROWS; r++)
        for (int i = 0; i < 4; i++)
            if (!ctrl_src(p->msrc[r][i]) || p->mdepth[r][i] < -mdepth_lim(r) || p->mdepth[r][i] > mdepth_lim(r))
                return 0;
    for (int k = 0; k < FX_PARAMS; k++)
        if (p->fx[k] < 0 || p->fx[k] > 100)
            return 0;
    for (int i = 0; i < 8; i++) {
        unsigned char c = (unsigned char)p->name[i];
        if (c < 0x20u || c > 0x7Eu)
            return 0;
    }
    return 1;
}

static int oracle_patch4_valid(const PatchV4 *p)
{
    PatchV3 v3;
    memcpy(&v3, p, sizeof v3);
    if (!oracle_patch3_valid(&v3))
        return 0;
    for (int i = 0; i < 4; i++) {
        if (p->env_vel[i] < -100 || p->env_vel[i] > 100 ||
            p->env_key[i] < -100 || p->env_key[i] > 100 ||
            !ctrl_src(p->lfo_rsrc[i]) ||
            p->lfo_rdepth[i] < -100 || p->lfo_rdepth[i] > 100)
            return 0;
    }
    return p->amp_vel >= 0 && p->amp_vel <= 100;
}

/* ------------------------- 1. Sizes, offsets, map ------------------------- */
static void test_sizes_and_map(void)
{
    _Static_assert(offsetof(PatchV4, v) == 0 && offsetof(PatchV4, g) == 76 && offsetof(PatchV4, name) == 129,
                   "PatchV4 v3 prefix offsets");
    _Static_assert(offsetof(PatchV4, env_vel) == 137 && offsetof(PatchV4, env_key) == 141 &&
                   offsetof(PatchV4, lfo_rsrc) == 145 && offsetof(PatchV4, lfo_rdepth) == 149 &&
                   offsetof(PatchV4, amp_vel) == 153, "PatchV4 appended field byte offsets");
    _Static_assert(offsetof(BankV4, group[0].p[0]) == 16, "group 0 p[0] at byte 16");
    _Static_assert(offsetof(BankV4, group[0].p[15]) == 16 + 15 * 154, "p[15] offset");
    _Static_assert(offsetof(BankV4, group[7].p[15]) == 7 * 2480 + 16 + 15 * 154, "slot 127 group/p offset");
    _Static_assert(offsetof(BankV4, manifest_gen) == 19840, "manifest_gen offset");
    _Static_assert(offsetof(BankV4, extcc) == 19944 && offsetof(BankV4, active_set) == 19948 &&
                   offsetof(BankV4, dirty) == 19949 && offsetof(BankV4, migrated) == 19950 &&
                   offsetof(BankV4, degraded) == 19951 && offsetof(BankV4, group_dirty) == 19952,
                   "BankV4 flag/extcc offsets");
    _Static_assert(BANK_VERSION_V1 == 0x50525301u && BANK_VERSION_V2 == 0x50525302u &&
                   BANK_VERSION_V3 == 0x50525303u && BANK_VERSION_V4 == 0x50525304u &&
                   BANK_VERSION == 0x50525302u &&
                   GROUP_MAGIC_V3 == 0x50524733u && GROUP_MAGIC_V4 == 0x50524734u &&
                   GROUP_FORMAT_VERSION_V3 == 3u && GROUP_FORMAT_VERSION_V4 == 4u,
                   "explicit v1..v4 and group version/magic constants");

    uint32_t map[OBJ_NOBJ];
    memcpy(map, map_prod, sizeof map);
    check(map_pairwise_valid(map), "production APP_STORE_MAP passes pairwise/region/historical check");
    check(OBJ_BANK == 0 && OBJ_PANEL == 1 && OBJ_BLE == 2 && OBJ_GRP0 == 3 && OBJ_GRP15 == 18 &&
          OBJ_NOBJ == 19, "object IDs: 0/1/2 historical, 3..18 groups, OBJ_NOBJ=19");
    check(bank_v4_group_object(0, 0) == 3 && bank_v4_group_object(0, 7) == 10 &&
          bank_v4_group_object(1, 0) == 11 && bank_v4_group_object(1, 7) == 18,
          "bank_v4_group_object mapping 3..18 (unchanged object IDs)");
    for (uint32_t g = 0; g < BANK_GROUPS; g++) {
        uint32_t o0 = bank_v4_group_object(0, g), o1 = bank_v4_group_object(1, g);
        check(map_prod[o0] == 0x97000u + 0x2000u * g && map_prod[o1] == 0xA7000u + 0x2000u * g,
              "group pair addresses unchanged from v3 map");
    }

    static const struct { uint32_t idx, val; } bad[] = {
        {3, 0xDB000u}, {4, 0x98000u}, {3, 0x97001u}, {18, 0xDB000u}, {3, 0xE0000u},
        {3, 0xE2000u}, {3, 0xE5000u}, {0, 0xFB000u}, {1, 0xDA000u}, {2, 0xDD000u},
        {3, 0x95000u}, {18, 0x93000u}, {10, 0xDC000u}, {11, 0xA5000u},
    };
    for (unsigned i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        memcpy(map, map_prod, sizeof map);
        map[bad[i].idx] = bad[i].val;
        char msg[96];
        snprintf(msg, sizeof msg, "bad map case %u rejected by pairwise map validator", i);
        check(!map_pairwise_valid(map), msg);
    }
    printf("sizes: PatchV4=%zu GroupObjV4=%zu ManifestV4=%zu BankV4=%zu (v3: Patch=%zu Group=%zu) PLAT_STORE_MAX=%u\n",
           sizeof(PatchV4), sizeof(GroupObjV4), sizeof(ManifestV4), sizeof(BankV4),
           sizeof(PatchV3), sizeof(GroupObjV3), (unsigned)PLAT_STORE_MAX);
}

/* ------------------------- 2. Defaults, independence, domains ------------------------- */
static void test_defaults_and_independence(void)
{
    static const char *const fnames[4] = {"GLASS   ", "FLINT   ", "MIST    ", "SINE    "};
    for (int s = 0; s < BANK_SLOTS; s++) {
        PatchV4 p;
        PatchV3 p3;
        factory_v4(&p, s);
        factory_v3(&p3, s);
        check(patch_v4_valid(&p) && oracle_patch4_valid(&p), "factory_v4 slot valid for all 0..127");
        check(patch4_v3_prefix_equal(&p, &p3) && patch4_v4_fields_neutral(&p),
              "factory_v4 exact 137-byte v3 prefix and neutral v4 defaults (0/OFF/amp_vel 100)");
        if (s < 4) {
            Patch f;
            factory(&f, s);
            check(memcmp(p.name, fnames[s], 8) == 0, "factory name space-padded 8 bytes");
            check(memcmp(&p.v[0][0], &f.v[0][0], sizeof f.v) == 0 && memcmp(p.g, f.g, sizeof f.g) == 0,
                  "factory 97-byte v2 prefix exact");
        } else {
            Patch d;
            patch_defaults(&d);
            check(memcmp(p.name, "INIT    ", 8) == 0, "slot 005..128 named INIT");
            check(p.v[MIX][0] == 76 && p.v[SUSTAIN][0] == 100 && p.g[FILTER_ON] == 0,
                  "INIT voicing defaults (MIX[0]=76, sustain, filter off)");
            for (int i = 0; i < 4; i++)
                check(p.v[RATIO][i] == 3, "INIT RATIO table index 3 (1.00)");
        }
        for (int r = 0; r < MSRC_ROWS; r++)
            for (int i = 0; i < 4; i++)
                check(p.msrc[r][i] == 0 && p.mdepth[r][i] == 0, "v3 routes default OFF (src 0, depth 0)");
        static const int8_t fx0[FX_PARAMS] = {20, 25, 50, 0, 50, 40, 50, 0};
        check(memcmp(p.fx, fx0, FX_PARAMS) == 0, "FX defaults with both mixes 0");
    }

    /* patch_v4_from_v3 keeps a non-trivial v3 patch byte-exact and resets only v4 fields. */
    PatchV3 src3;
    pattern_patch3(&src3, 777u);
    PatchV4 dst4;
    memset(&dst4, 0x5A, sizeof dst4);
    patch_v4_from_v3(&dst4, &src3);
    check(patch4_v3_prefix_equal(&dst4, &src3) && patch4_v4_fields_neutral(&dst4) && patch_v4_valid(&dst4),
          "patch_v4_from_v3 preserves all 137 v3 bytes and neutralizes the 17 new bytes");

    /* Empty flash load: 001..004 factory, 005..128 INIT, zero writes. */
    memset(nor, 0xFF, sizeof nor);
    reset_flash_counters();
    BankV4 b;
    int nowrite = 0;
    check(bank_v4_load_io(&b, &IO_REAL) == 0 && !b.dirty && !b.migrated && !b.degraded,
          "empty store loads factory/INIT defaults with clean flags");
    check(bank_v4_ram_valid(&b) && boot_load(&b, &nowrite) == 0 && nowrite, "empty boot writes nothing");

    BankV4 ref = b;
    /* Edit slot 4 (005 INIT) and slot 127 (128 INIT): all other 126 slots untouched. */
    pattern_patch(&b.group[0].p[4], 4242u);
    pattern_patch(&b.group[7].p[15], 9999u);
    check(bank_v4_ram_valid(&b), "edited slot 4 and slot 127 keep BankV4 valid");
    int diffs = 0;
    for (int s = 0; s < BANK_SLOTS; s++) {
        const PatchV4 *pa = &b.group[s / 16].p[s % 16];
        const PatchV4 *pb = &ref.group[s / 16].p[s % 16];
        if (memcmp(pa, pb, sizeof *pa) != 0)
            diffs++;
    }
    check(diffs == 2, "128 slots independent: editing 2 leaves exactly the other 126 untouched");

    /* Verify audio render works on INIT and slot 127 through production engine_set_v4. */
    engine_init_v4(&b.group[7].p[15]);
    engine_note(0, 60, 110);
    int32_t lr[2 * 128];
    uint64_t acc = 0;
    for (int i = 0; i < 20; i++) {
        engine_render(lr, 128, 4096);
        for (int k = 0; k < 256; k++)
            acc |= (uint64_t)lr[k];
    }
    engine_stop();
    check(acc != 0, "INIT slot 128 renders non-zero audio through engine_set/init_v4");
}

static void test_domains_exhaustive(void)
{
    PatchV4 p;
    patch_v4_defaults(&p);
    /* Every v[PARAMS][4] and g[GLOBALS] byte position across all 256 values. */
    for (int j = 0; j < PARAMS; j++)
        for (int i = 0; i < 4; i++)
            for (int b = 0; b < 256; b++) {
                patch_v4_defaults(&p);
                p.v[j][i] = (int8_t)b;
                check(patch_v4_valid(&p) == oracle_patch4_valid(&p), "v[j][i] exhaustive domain matches oracle");
            }
    for (int j = 0; j < GLOBALS; j++)
        for (int b = 0; b < 256; b++) {
            patch_v4_defaults(&p);
            p.g[j] = (int8_t)b;
            check(patch_v4_valid(&p) == oracle_patch4_valid(&p), "g[j] exhaustive domain matches oracle");
        }
    for (int r = 0; r < MSRC_ROWS; r++)
        for (int i = 0; i < 4; i++)
            for (int b = 0; b < 256; b++) {
                patch_v4_defaults(&p);
                p.msrc[r][i] = (int8_t)b;
                int sv = (int)(int8_t)b;
                check(patch_v4_valid(&p) == ctrl_src(sv), "msrc exhaustive byte domain");

                patch_v4_defaults(&p);
                p.mdepth[r][i] = (int8_t)b;
                check(patch_v4_valid(&p) == (sv >= -mdepth_lim(r) && sv <= mdepth_lim(r)),
                      "mdepth exhaustive byte domain");
            }
    for (int k = 0; k < FX_PARAMS; k++)
        for (int b = 0; b < 256; b++) {
            patch_v4_defaults(&p);
            p.fx[k] = (int8_t)b;
            int sv = (int)(int8_t)b;
            check(patch_v4_valid(&p) == (sv >= 0 && sv <= 100), "fx exhaustive byte domain");
        }
    for (int pos = 0; pos < 8; pos++)
        for (int b = 0; b < 256; b++) {
            patch_v4_defaults(&p);
            p.name[pos] = (char)b;
            check(patch_v4_valid(&p) == (b >= 0x20 && b <= 0x7E), "name exhaustive byte domain");
        }

    /* New P2.1 fields: exhaustive 256-value byte sweeps on every element and independent oracle. */
    for (int i = 0; i < 4; i++) {
        for (int b = 0; b < 256; b++) {
            int sv = (int)(int8_t)b;

            patch_v4_defaults(&p);
            p.env_vel[i] = (int8_t)b;
            check(patch_v4_valid(&p) == (sv >= -100 && sv <= 100) &&
                  oracle_patch4_valid(&p) == (sv >= -100 && sv <= 100),
                  "env_vel exhaustive byte domain -100..100");

            patch_v4_defaults(&p);
            p.env_key[i] = (int8_t)b;
            check(patch_v4_valid(&p) == (sv >= -100 && sv <= 100) &&
                  oracle_patch4_valid(&p) == (sv >= -100 && sv <= 100),
                  "env_key exhaustive byte domain -100..100");

            patch_v4_defaults(&p);
            p.lfo_rsrc[i] = (int8_t)b;
            check(patch_v4_valid(&p) == ctrl_src(sv) && oracle_patch4_valid(&p) == ctrl_src(sv),
                  "lfo_rsrc exhaustive byte domain OFF or E1..X4 (O1..O4 rejected)");

            patch_v4_defaults(&p);
            p.lfo_rdepth[i] = (int8_t)b;
            check(patch_v4_valid(&p) == (sv >= -100 && sv <= 100) &&
                  oracle_patch4_valid(&p) == (sv >= -100 && sv <= 100),
                  "lfo_rdepth exhaustive byte domain -100..100");
        }
        /* Depth preserved on OFF: src == NONE with non-zero in-range depth is valid. */
        patch_v4_defaults(&p);
        p.lfo_rsrc[i] = NONE;
        p.lfo_rdepth[i] = (i & 1) ? -87 : 63;
        check(patch_v4_valid(&p), "lfo_rsrc OFF with non-zero in-range lfo_rdepth accepted");
        patch_v4_defaults(&p);
        p.lfo_rsrc[i] = O1;
        check(!patch_v4_valid(&p), "lfo_rsrc O1 oscillator source rejected (control-only)");
        p.lfo_rsrc[i] = O4;
        check(!patch_v4_valid(&p), "lfo_rsrc O4 oscillator source rejected (control-only)");
    }
    for (int b = 0; b < 256; b++) {
        patch_v4_defaults(&p);
        p.amp_vel = (int8_t)b;
        int sv = (int)(int8_t)b;
        check(patch_v4_valid(&p) == (sv >= 0 && sv <= 100) &&
              oracle_patch4_valid(&p) == (sv >= 0 && sv <= 100),
              "amp_vel exhaustive byte domain 0..100");
    }

    /* BankV4 extcc domain and header invariants via bank_v4_ram_valid. */
    BankV4 b;
    memset(&b, 0, sizeof b);
    memset(nor, 0xFF, sizeof nor);
    reset_flash_counters();
    bank_v4_load_io(&b, &IO_REAL);
    for (int i = 0; i < 4; i++)
        for (int v = 0; v < 256; v++) {
            uint8_t old = b.extcc[i];
            b.extcc[i] = (uint8_t)v;
            check(bank_v4_ram_valid(&b) == (v <= 119), "bank_v4_ram_valid extcc exhaustive 0..255");
            b.extcc[i] = old;
        }
    for (int s = 0; s < 2; s++) {
        b.active_set = (uint8_t)s;
        check(bank_v4_ram_valid(&b) == (s == 0), "active_set 0 valid with group h.set 0, 1 invalid");
    }
    b.active_set = 0;
    uint32_t old_magic = b.group[2].h.magic;
    b.group[2].h.magic = GROUP_MAGIC_V3;
    check(!bank_v4_ram_valid(&b), "RAM group with PRG3 magic rejected by bank_v4_ram_valid");
    b.group[2].h.magic = old_magic;

    /* bank_v4_save_io domain gate refuses out-of-range new v4 fields with -3 and zero store saves. */
    static const struct { const char *name; int kind, idx; int8_t val; } badf[] = {
        {"env_vel", 0, 0, 101}, {"env_vel", 0, 3, -101}, {"env_key", 1, 2, 101}, {"env_key", 1, 0, -101},
        {"lfo_rsrc", 2, 1, O1}, {"lfo_rsrc", 2, 3, O4}, {"lfo_rsrc", 2, 0, 19}, {"lfo_rsrc", 2, 2, -1},
        {"lfo_rdepth", 3, 2, 101}, {"lfo_rdepth", 3, 1, -101}, {"amp_vel", 4, 0, 101}, {"amp_vel", 4, 0, -1},
    };
    for (unsigned k = 0; k < sizeof badf / sizeof badf[0]; k++) {
        BankV4 bad = b;
        PatchV4 *pp = &bad.group[7].p[15]; /* include slot 128 in domain gate */
        if (badf[k].kind == 0) pp->env_vel[badf[k].idx] = badf[k].val;
        if (badf[k].kind == 1) pp->env_key[badf[k].idx] = badf[k].val;
        if (badf[k].kind == 2) pp->lfo_rsrc[badf[k].idx] = badf[k].val;
        if (badf[k].kind == 3) pp->lfo_rdepth[badf[k].idx] = badf[k].val;
        if (badf[k].kind == 4) pp->amp_vel = badf[k].val;
        bad.dirty = 1;
        memcpy(nor_snap, nor, sizeof nor);
        reset_flash_counters();
        check(bank_v4_save_io(&bad, &IO_REAL) == -3 && flash_ops == 0 &&
              memcmp(nor, nor_snap, sizeof nor) == 0 && bad.dirty == 1,
              "bank_v4_save_io rejects out-of-domain new v4 field with -3 and 0 flash writes");
    }
}

/* ------------------------- 3. Migration, PCM neutrality, render ------------------------- */
static uint64_t hash_pcm_v2(const Patch *p, int mid_set)
{
    engine_init(p);
    int32_t lr[2 * 128];
    uint64_t h = 1469598103934665603ull;
    engine_note(0, 60, 100);
    engine_note(1, 64, 90);
    engine_cc(1, 127);
    engine_bend(12000);
    for (int b = 0; b < 120; b++) {
        if (b == 70)
            engine_note(0, 60, 0);
        if (b == 50 && mid_set)
            engine_set(p);
        engine_render(lr, 128, 4096);
        for (int i = 0; i < 2 * 128; i++) {
            h ^= (uint32_t)lr[i];
            h *= 1099511628211ull;
        }
    }
    engine_stop();
    return h;
}

static uint64_t hash_pcm_v3(const PatchV3 *p, int mid_set)
{
    engine_init_v3(p);
    int32_t lr[2 * 128];
    uint64_t h = 1469598103934665603ull;
    engine_note(0, 60, 100);
    engine_note(1, 64, 90);
    engine_cc(1, 127);
    engine_bend(12000);
    for (int b = 0; b < 120; b++) {
        if (b == 70)
            engine_note(0, 60, 0);
        if (b == 50 && mid_set)
            engine_set_v3(p);
        engine_render(lr, 128, 4096);
        for (int i = 0; i < 2 * 128; i++) {
            h ^= (uint32_t)lr[i];
            h *= 1099511628211ull;
        }
    }
    engine_stop();
    return h;
}

static uint64_t hash_pcm_v4(const PatchV4 *p, int mid_set)
{
    engine_init_v4(p);
    int32_t lr[2 * 128];
    uint64_t h = 1469598103934665603ull;
    engine_note(0, 60, 100);
    engine_note(1, 64, 90);
    engine_cc(1, 127);
    engine_bend(12000);
    for (int b = 0; b < 120; b++) {
        if (b == 70)
            engine_note(0, 60, 0);
        if (b == 50 && mid_set)
            engine_set_v4(p);
        engine_render(lr, 128, 4096);
        for (int i = 0; i < 2 * 128; i++) {
            h ^= (uint32_t)lr[i];
            h *= 1099511628211ull;
        }
    }
    engine_stop();
    return h;
}

static void test_migration_and_render(void)
{
    Bank v2;
    bank_defaults(&v2);
    for (int k = 0; k < 4; k++) {
        PatchV3 pv;
        pattern_patch3(&pv, 900u + (uint32_t)k * 17u);
        memcpy(v2.slot[k].v, pv.v, sizeof v2.slot[k].v);
        memcpy(v2.slot[k].g, pv.g, sizeof v2.slot[k].g);
        check(patch_valid(&v2.slot[k]), "fixture v2 patch valid");
    }
    v2.extcc[0] = 0; v2.extcc[1] = 74; v2.extcc[2] = 119; v2.extcc[3] = 10;

    uint8_t cal[32];
    for (int i = 0; i < 32; i++)
        cal[i] = (uint8_t)(0x30 + i);
    memset(nor, 0xFF, sizeof nor);
    reset_flash_counters();
    seed_obj(OBJ_PANEL, cal, sizeof cal);
    seed_obj(OBJ_BANK, &v2, sizeof v2);
    memcpy(nor_snap, nor, sizeof nor);
    reset_flash_counters();

    BankV4 b;
    int nowrite = 0;
    int kind = bank_v4_load_io(&b, &IO_REAL);
    check(kind == 1 && flash_ops == 0 && memcmp(nor, nor_snap, sizeof nor) == 0,
          "v2 migration in RAM performs ZERO flash writes (1 MiB byte-identical)");
    (void)nowrite;
    check(b.migrated == 1 && b.dirty == 0 && b.degraded == 0 && b.group_dirty == 0xFFu,
          "v2 migrated=1, dirty=0 (SAVE still writes), group_dirty all");
    check(bank_v4_ram_valid(&b), "migrated v2 BankV4 RAM valid");
    check(memcmp(b.extcc, v2.extcc, 4) == 0, "v2 extcc preserved in migration");
    static const char *const fnames[4] = {"GLASS   ", "FLINT   ", "MIST    ", "SINE    "};
    for (int k = 0; k < 4; k++) {
        PatchV4 *p4 = &b.group[0].p[k];
        check(patch4_v4_fields_neutral(p4), "v1/v2 migrated patch has neutral v4 fields");
        check(memcmp(&p4->v[0][0], &v2.slot[k].v[0][0], 76) == 0 && memcmp(p4->g, v2.slot[k].g, 21) == 0,
              "v2 97-byte payload preserved byte-exact");
        check(memcmp(p4->name, fnames[k], 8) == 0, "migrated slot name preserved (001 GLASS etc.)");
        Patch as_patch;
        memcpy(&as_patch, p4, sizeof as_patch);
        PatchV3 p3_view;
        memcpy(&p3_view, p4, sizeof p3_view);
        check(hash_pcm_v2(&v2.slot[k], 1) == hash_pcm_v4(p4, 1) &&
              hash_pcm_v3(&p3_view, 1) == hash_pcm_v4(p4, 1),
              "migrated v4 renders bit-identical PCM to v2 and v3 (init/set wrappers)");
        PatchV4 name_only = *p4;
        memcpy(name_only.name, "OTHER123", 8);
        check(hash_pcm_v4(p4, 0) == hash_pcm_v4(&name_only, 0),
              "preset name leaves PCM bit-identical");
        PatchV4 chorus_only = *p4;
        chorus_only.fx[FX_CH_MIX] = 100;
        check(hash_pcm_v4(p4, 0) != hash_pcm_v4(&chorus_only, 0),
              "Chorus Mix still changes audio PCM (v3 FX preserved)");
        PatchV4 plate_only = *p4;
        plate_only.fx[FX_PL_MIX] = 80;
        check(hash_pcm_v4(p4, 0) != hash_pcm_v4(&plate_only, 0),
              "Plate Mix still changes audio PCM (v3 FX preserved)");

        /* P2.2 ENV/Amp fields intentionally affect PCM (measured independently
         * in tests/response.c). This migrated fixture has no audible LFO
         * consumer, so LFO Rate alone stays PCM-neutral on it. */
        PatchV4 p4_extreme = *p4;
        for (int i = 0; i < 4; i++) {
            p4_extreme.env_vel[i] = (i & 1) ? 100 : -100;
            p4_extreme.env_key[i] = (i & 1) ? -100 : 100;
        }
        p4_extreme.amp_vel = 0;
        check(patch_v4_valid(&p4_extreme) && hash_pcm_v4(p4, 0) != hash_pcm_v4(&p4_extreme, 0),
              "P2.2 non-neutral ENV/Amp fields audibly change the neutral render");
        PatchV4 p4_lfo = *p4;
        for (int i = 0; i < 4; i++) {
            p4_lfo.lfo_rsrc[i] = X1 + i;
            p4_lfo.lfo_rdepth[i] = -100;
        }
        check(hash_pcm_v4(p4, 0) == hash_pcm_v4(&p4_lfo, 0),
              "P2.3 LFO Rate fields stay PCM-neutral on an unrouted fixture");
    }
    for (int s = 4; s < BANK_SLOTS; s++) {
        PatchV4 d;
        patch_v4_defaults(&d);
        check(memcmp(&b.group[s / 16].p[s % 16], &d, sizeof d) == 0, "migrated v2 slots 4..127 are INIT v4");
    }

    /* P2.3 audible route: an LFO whose rate is modulated must change PCM when
     * that LFO drives an audible PD route (single appropriate fixture). */
    PatchV4 lfo_fixture;
    patch_v4_defaults(&lfo_fixture);
    lfo_fixture.v[MIX][0] = 100;
    lfo_fixture.v[SUSTAIN][0] = 100;
    lfo_fixture.v[RELEASE][0] = 50;
    lfo_fixture.v[PD_SRC][0] = L1;
    lfo_fixture.v[DEPTH][0] = 100;
    lfo_fixture.v[WAVE_A][0] = SAW;
    lfo_fixture.v[RATE][0] = 50;
    lfo_fixture.lfo_rsrc[0] = VEL;
    lfo_fixture.lfo_rdepth[0] = 100;
    check(patch_v4_valid(&lfo_fixture), "P2.3 LFO Rate audible fixture valid");
    PatchV4 lfo_fixture_neutral = lfo_fixture;
    lfo_fixture_neutral.lfo_rdepth[0] = 0;
    check(hash_pcm_v4(&lfo_fixture_neutral, 0) != hash_pcm_v4(&lfo_fixture, 0),
          "P2.3 active LFO Rate route audibly changes a routed fixture");

    /* v1 migration (276 B): default CCs, v1->v2 conversion, zero writes. */
    BankV1 v1;
    memset(&v1, 0, sizeof v1);
    v1.version = BANK_VERSION_V1;
    static const int8_t lo17[17] = {-100, 0, 0, -100, 0, 0, 0, 0, 0, -99, 0, 0, 0, 0, 0, 0, 0};
    static const int8_t hi17[17] = {100, 12, 100, 100, 12, 4, 5, 100, 18, 99, 100, 100, 100, 100, 100, 3, 1};
    for (int k = 0; k < 4; k++)
        for (int j = 0; j < 17; j++)
            for (int i = 0; i < 4; i++) {
                unsigned span = (unsigned)(hi17[j] - lo17[j] + 1);
                v1.slot[k].v[j][i] = (int8_t)(lo17[j] + (int)((k * 71u + j * 37u + i * 13u + 5u) % span));
            }
    Bank v1_dec;
    check(bank_decode(&v1_dec, &v1, sizeof v1) == 2, "v1 fixture valid for bank_decode");

    memset(nor, 0xFF, sizeof nor);
    reset_flash_counters();
    seed_obj(OBJ_BANK, &v1, sizeof v1);
    memcpy(nor_snap, nor, sizeof nor);
    reset_flash_counters();
    kind = bank_v4_load_io(&b, &IO_REAL);
    check(kind == 2 && flash_ops == 0 && memcmp(nor, nor_snap, sizeof nor) == 0 && b.migrated == 1 && b.dirty == 0,
          "v1 migrated in RAM without flash write, migrated=1 dirty=0");
    for (int k = 0; k < 4; k++) {
        check(memcmp(&b.group[0].p[k].v[0][0], &v1_dec.slot[k].v[0][0], 97) == 0,
              "v1 slot migrated through shared bank_decode matches 97-byte prefix");
        check(patch4_v4_fields_neutral(&b.group[0].p[k]), "v1 migrated patch has neutral v4 fields");
    }
    const uint8_t defcc[4] = BANK_CC_DEFAULT;
    check(memcmp(b.extcc, defcc, 4) == 0, "v1 gets default CC map {1,2,11,64}");

    /* A/B seq selection: v1 in A (seq 1), v2 in B (seq 2) -> picks v2. */
    seed_obj(OBJ_BANK, &v2, sizeof v2);
    kind = bank_v4_load_io(&b, &IO_REAL);
    check(kind == 1 && memcmp(b.extcc, v2.extcc, 4) == 0, "A/B seq selection picks newer v2 copy");
}

/* ------------------------- 3b. Targeted v3 -> v4 migration ------------------------- */
static PatchV3 v3_ref_active[128], v3_ref_inactive[128];
static ManifestV3 v3_manifest_ref;

static void seed_native_v3_bank(uint32_t aset)
{
    memset(nor, 0xFF, sizeof nor);
    reset_flash_counters();
    uint8_t cal[32], ble[16];
    for (int i = 0; i < 32; i++) cal[i] = (uint8_t)(0x40 + i);
    for (int i = 0; i < 16; i++) ble[i] = (uint8_t)(0x90 + i);
    seed_obj(OBJ_PANEL, cal, sizeof cal);
    seed_obj(OBJ_BLE, ble, sizeof ble);

    ManifestV3 m3;
    memset(&m3, 0, sizeof m3);
    m3.version = BANK_VERSION_V3;
    m3.bytes = sizeof m3;
    m3.active_set = aset;
    m3.gen = 900u + aset * 37u; /* non-trivial watermark, != group_gen */
    m3.extcc[0] = 14; m3.extcc[1] = 22; m3.extcc[2] = 64; m3.extcc[3] = 119;
    for (uint32_t g = 0; g < BANK_GROUPS; g++)
        m3.group_gen[g] = 100u + aset * 13u + 7u * g; /* non-1..8 tags */

    for (uint32_t set = 0; set < BANK_SETS; set++) {
        for (uint32_t g = 0; g < BANK_GROUPS; g++) {
            GroupObjV3 go;
            go.h.magic = GROUP_MAGIC_V3;
            go.h.version = (uint16_t)GROUP_FORMAT_VERSION_V3;
            go.h.group = (uint16_t)g;
            go.h.set = set;
            /* Inactive set carries stale valid v3 groups with unrelated tags. */
            go.h.gen = (set == aset) ? m3.group_gen[g] : (1500u + 11u * g);
            for (int k = 0; k < GROUP_SLOTS; k++) {
                uint32_t slot = g * GROUP_SLOTS + (uint32_t)k;
                if (set == aset) {
                    pattern_patch3(&go.p[k], 20000u + slot * 37u);
                    v3_ref_active[slot] = go.p[k];
                } else {
                    pattern_patch3(&go.p[k], 60000u + slot * 41u);
                    v3_ref_inactive[slot] = go.p[k];
                }
            }
            if (set == aset) {
                go.p[15].v[INDEX][0] = -73; /* preset 128 distinctive marker */
                memcpy(go.p[15].name, "SLOT128!", 8);
                v3_ref_active[g * GROUP_SLOTS + 15] = go.p[15];
            }
            seed_obj(bank_v4_group_object(set, g), &go, sizeof go);
        }
    }
    seed_obj(OBJ_BANK, &m3, sizeof m3);
    v3_manifest_ref = m3;
}

static void test_v3_migration_targeted(void)
{
    for (uint32_t aset = 0; aset < 2; aset++) {
        uint32_t target = 1u - aset;
        seed_native_v3_bank(aset);
        uint8_t nor_v3[0x100000];
        memcpy(nor_v3, nor, sizeof nor);
        reset_flash_counters(); /* exclude fixture seeding ops from boot write/op counter */
        uint8_t cal_snap[4096];
        memcpy(cal_snap, nor + 0xDC000u, sizeof cal_snap);

        BankV4 b;
        int nowrite = 0;
        int kind = boot_load(&b, &nowrite);
        check(kind == 3 && nowrite && flash_ops == 0 && memcmp(nor, nor_v3, sizeof nor) == 0,
              "v3 native bank loads as kind 3 migration with 0 flash writes / 1 MiB unchanged");
        check(b.migrated == 1 && b.dirty == 0 && b.degraded == 0 && b.active_set == aset &&
              b.group_dirty == 0xFFu && bank_v4_ram_valid(&b),
              "v3 migration RAM flags migrated=1 dirty=0 degraded=0 and preserves active_set");
        check(memcmp(b.extcc, v3_manifest_ref.extcc, 4) == 0, "v3 migration preserves manifest CCs");

        int active_matches = 0, inactive_matches = 0, neutral_ok = 1;
        for (int s = 0; s < BANK_SLOTS; s++) {
            const PatchV4 *p4 = &b.group[s / 16].p[s % 16];
            if (patch4_v3_prefix_equal(p4, &v3_ref_active[s]))
                active_matches++;
            if (patch4_v3_prefix_equal(p4, &v3_ref_inactive[s]))
                inactive_matches++;
            if (!patch4_v4_fields_neutral(p4))
                neutral_ok = 0;
        }
        check(active_matches == 128 && inactive_matches == 0 && neutral_ok,
              "v3 migration preserves all 128 active v3 patches (137 B exact) and neutral v4 defaults");
        check(b.group[7].p[15].v[INDEX][0] == -73 && memcmp(b.group[7].p[15].name, "SLOT128!", 8) == 0 &&
              patch4_v4_fields_neutral(&b.group[7].p[15]),
              "v3 preset 128 values and name preserved with neutral v4 fields");

        /* PCM neutrality vs v3 for migrated patches. Response defaults are
         * neutral; LFO Rate neutralizes with zero depth or OFF sources. */
        for (int s = 0; s < BANK_SLOTS; s += 21) {
            PatchV4 p4 = b.group[s / 16].p[s % 16];
            uint64_t h3 = hash_pcm_v3(&v3_ref_active[s], 1);
            check(hash_pcm_v4(&p4, 1) == h3, "migrated v3->v4 PCM bit-identical to v3");
            PatchV4 p4_zero = p4;
            p4_zero.lfo_rsrc[0] = E1; p4_zero.lfo_rsrc[1] = VEL;
            p4_zero.lfo_rsrc[2] = KEY; p4_zero.lfo_rsrc[3] = X3;
            for (int i = 0; i < 4; i++)
                p4_zero.lfo_rdepth[i] = 0;
            check(hash_pcm_v4(&p4_zero, 1) == h3,
                  "LFO Rate with non-OFF sources and zero depth remains PCM-neutral");
            PatchV4 p4_off = p4;
            for (int i = 0; i < 4; i++) {
                p4_off.lfo_rsrc[i] = NONE;
                p4_off.lfo_rdepth[i] = (int8_t)(i & 1 ? -100 : 100);
            }
            check(hash_pcm_v4(&p4_off, 1) == h3,
                  "LFO Rate with OFF sources and nonzero depths remains PCM-neutral");
        }

        /* First explicit SAVE v4 on inactive set: log exact order, wear, untouched active v3 set. */
        b.group[7].p[15].env_vel[1] = 88;
        b.group[7].p[15].lfo_rsrc[3] = X4;
        b.group[7].p[15].lfo_rdepth[3] = -66;
        b.group[7].p[15].amp_vel = 41;
        bank_v4_touch_group(&b, 7);
        b.extcc[1] = 55;
        bank_v4_touch_cc(&b);
        memcpy(nor_snap, nor, sizeof nor);
        reset_flash_counters();
        n_saved_objs = 0;
        check(bank_v4_save_io(&b, &IO_LOG) == 1, "first explicit v4 SAVE after v3 migration returns 1");
        uint32_t exp_objs[9];
        for (uint32_t g = 0; g < BANK_GROUPS; g++)
            exp_objs[g] = bank_v4_group_object(target, g);
        exp_objs[8] = OBJ_BANK;
        expect_saved_objs(exp_objs, 9, "first v4 SAVE writes 8 inactive-set v4 groups then manifest LAST");
        check(erase_ops == 9 && prog_ops == 90 && flash_ops == 99,
              "v4 2480 B groups: first SAVE = 9 erases + 90 programs = 99 ops");
        uint32_t v3_span_base = aset ? 0xA7000u : 0x97000u;
        check(memcmp(nor + v3_span_base, nor_snap + v3_span_base, 0x10000u) == 0,
              "active v3 group set (all 8 A/B pairs) byte-identical after first v4 SAVE");
        check(memcmp(nor + 0xFC000u, nor_snap + 0xFC000u, 0x1000u) == 0 &&
              memcmp(nor + 0xFD000u, nor_snap + 0xFD000u, 0x1000u) != 0,
              "v3 manifest in OBJ_BANK copy A untouched; v4 manifest committed in copy B");
        check(non_group_sectors_untouched(nor_snap, nor), "calibration, BLE and non-store sectors untouched");
        check(memcmp(nor + 0xDC000u, cal_snap, sizeof cal_snap) == 0, "OBJ_PANEL calibration exact");

        BankV4 rb;
        check(boot_load(&rb, &nowrite) == 4 && nowrite && !rb.degraded && !rb.migrated && !rb.dirty &&
              rb.active_set == target && user_bank_equal(&rb, &b),
              "reboot after v3->v4 SAVE loads native v4 (kind 4) with all 128 patches + CCs exact");
        check(rb.group[7].p[15].env_vel[1] == 88 && rb.group[7].p[15].lfo_rsrc[3] == X4 &&
              rb.group[7].p[15].lfo_rdepth[3] == -66 && rb.group[7].p[15].amp_vel == 41 &&
              rb.group[7].p[15].v[INDEX][0] == -73,
              "slot 128 non-zero v4 fields and v3 value survive reboot");
        int v3_kept = 1;
        for (int s = 0; s < BANK_SLOTS; s++)
            if (!patch4_v3_prefix_equal(&rb.group[s / 16].p[s % 16], &v3_ref_active[s]))
                v3_kept = 0;
        check(v3_kept, "all 128 v3 137-byte prefixes still byte-exact after SAVE and reload");

        /* Degraded v3 group during v3 migration: 8 corruption modes on one group. */
        uint32_t bad_g = aset == 0 ? 5u : 0u;
        for (int mode = 0; mode < 8; mode++) {
            memcpy(nor, nor_v3, sizeof nor);
            reset_flash_counters();
            uint32_t obj = bank_v4_group_object(aset, bad_g);
            uint32_t base = map_prod[obj];
            if (mode == 0) {
                nor[base + 256 + 40] ^= 0x40;
                nor[base + 0x1000u + 256 + 40] ^= 0x40;
            } else if (mode == 7) {
                memset(nor + base, 0xFF, 0x2000u); /* mode 7: erased pair */
            } else {
                GroupObjV3 f3;
                check(st_load(obj, &f3, sizeof f3) == (int)sizeof f3, "load v3 group for forging");
                uint8_t bigbuf[2480];
                memset(bigbuf, 0, sizeof bigbuf);
                memcpy(bigbuf, &f3, sizeof f3);
                if (mode == 1) seed_obj(obj, &f3, sizeof f3 - 1u);       /* 2207 B */
                else if (mode == 2) seed_obj(obj, bigbuf, 2480u);         /* 2480 B size on v3 set */
                else if (mode == 3) { f3.h.magic = GROUP_MAGIC_V4; seed_obj(obj, &f3, sizeof f3); }
                else if (mode == 4) { f3.h.version = 4; seed_obj(obj, &f3, sizeof f3); }
                else if (mode == 5) { f3.p[0].msrc[0][0] = O1; seed_obj(obj, &f3, sizeof f3); }
                else if (mode == 6) { f3.h.gen = v3_manifest_ref.group_gen[bad_g] + 1u; seed_obj(obj, &f3, sizeof f3); }
            }
            memcpy(nor_snap, nor, sizeof nor);
            reset_flash_counters();
            BankV4 bd;
            kind = bank_v4_load_io(&bd, &IO_REAL);
            check(kind == 3 && flash_ops == 0 && memcmp(nor, nor_snap, sizeof nor) == 0 &&
                  bd.migrated == 1 && bd.degraded == 1 && bd.dirty == 1 && bd.active_set == aset &&
                  bank_v4_ram_valid(&bd),
                  "corrupt v3 group during v3 migration degrades only in RAM, 0 flash writes");
            int bad_is_init = 1, others_ok = 1;
            PatchV4 init4;
            patch_v4_defaults(&init4);
            for (int k = 0; k < GROUP_SLOTS; k++)
                if (memcmp(&bd.group[bad_g].p[k], &init4, sizeof init4) != 0)
                    bad_is_init = 0;
            for (uint32_t g2 = 0; g2 < BANK_GROUPS; g2++)
                for (int k = 0; k < GROUP_SLOTS; k++) {
                    int s = (int)(g2 * GROUP_SLOTS + (uint32_t)k);
                    if (g2 != bad_g &&
                        (!patch4_v3_prefix_equal(&bd.group[g2].p[k], &v3_ref_active[s]) ||
                         !patch4_v4_fields_neutral(&bd.group[g2].p[k])))
                        others_ok = 0;
                }
            check(bad_is_init && others_ok && memcmp(bd.extcc, v3_manifest_ref.extcc, 4) == 0,
                  "degraded v3 group replaced by INIT v4; other 112 v3 patches and CCs preserved");
            check(bank_v4_save_io(&bd, &IO_REAL) == 1 && !bd.degraded && !bd.migrated && !bd.dirty,
                  "SAVE after degraded v3 migration writes v4 and clears flags");
            BankV4 rb2;
            check(boot_load(&rb2, &nowrite) == 4 && nowrite && !rb2.degraded && user_bank_equal(&rb2, &bd),
                  "reboot after degraded v3 repair SAVE loads clean native v4");
        }

        /* Domain-invalid v3 manifest (52 B size, version V3): clean factory fallback, 0 writes. */
        for (int t = 0; t < 7; t++) {
            ManifestV3 bad = v3_manifest_ref;
            if (t == 0) bad.active_set = 2;
            if (t == 1) bad.gen = 0;
            if (t == 2) bad.gen = 0xFFFFFFFFu;
            if (t == 3) bad.extcc[0] = 120;
            if (t == 4) bad.group_gen[2] = 0;
            if (t == 5) bad.group_gen[5] = bad.gen;
            if (t == 6) bad.bytes = 51;
            memcpy(nor, nor_v3, sizeof nor);
            reset_flash_counters();
            seed_obj(OBJ_BANK, &bad, sizeof bad);
            memcpy(nor_snap, nor, sizeof nor);
            reset_flash_counters();
            BankV4 bf;
            check(bank_v4_load_io(&bf, &IO_REAL) == 0 && flash_ops == 0 &&
                  memcmp(nor, nor_snap, sizeof nor) == 0 && !bf.degraded && !bf.migrated && !bf.dirty &&
                  bf.group[0].p[0].name[0] == 'G' && patch4_v4_fields_neutral(&bf.group[7].p[15]),
                  "domain-invalid v3 manifest rejected to clean factory defaults, 0 flash writes");
        }
    }
}

/* ------------------------- 4. Corruption, wrong sizes, degradation (native v4) ------------------------- */
static void test_corruption_and_sizes(void)
{
    BankV4 b, saved;
    int nowrite = 0;

    static const uint32_t sizes[] = {1, 4, 51, 53, 200, 275, 277, 395, 397, 2208, 2479, 2480, 3840};
    uint8_t buf[3840];
    memset(buf, 0, sizeof buf);
    Bank bdef;
    bank_defaults(&bdef);
    memcpy(buf, &bdef, sizeof bdef);
    ManifestV4 m0;
    memset(&m0, 0, sizeof m0);
    m0.version = BANK_VERSION_V4; m0.bytes = sizeof m0; m0.active_set = 0; m0.gen = 9;
    m0.extcc[0] = 1; m0.extcc[1] = 2; m0.extcc[2] = 11; m0.extcc[3] = 64;
    for (int g = 0; g < BANK_GROUPS; g++)
        m0.group_gen[g] = (uint32_t)(g + 1);
    for (unsigned si = 0; si < sizeof(sizes) / sizeof(sizes[0]); si++) {
        uint32_t sz = sizes[si];
        if (sz < sizeof(ManifestV4))
            memcpy(buf, &m0, sizeof m0);
        memset(nor, 0xFF, sizeof nor);
        reset_flash_counters();
        seed_obj(OBJ_BANK, buf, sz);
        memcpy(nor_snap, nor, sizeof nor);
        reset_flash_counters();
        check(bank_v4_load_io(&b, &IO_REAL) == 0 && flash_ops == 0 && memcmp(nor, nor_snap, sizeof nor) == 0 &&
              !b.dirty && !b.migrated && !b.degraded, "wrong-size OBJ_BANK rejected to clean defaults, 0 writes");
        check(b.group[0].p[0].name[0] == 'G' && b.group[0].p[3].name[0] == 'S' &&
              b.group[0].p[4].name[0] == 'I' && b.group[7].p[15].name[0] == 'I' &&
              patch4_v4_fields_neutral(&b.group[7].p[15]),
              "wrong-size fallback has factory 001-004 and INIT 005-128 with neutral v4 fields");
    }
    /* Oversized (> 3840 B) header in OBJ_BANK: st_size refuses before load -> factory, 0 writes. */
    memset(nor, 0xFF, sizeof nor);
    reset_flash_counters();
    uint8_t *sec = nor + 0xFC000u;
    st_hdr_t h;
    memset(&h, 0xFF, sizeof h);
    h.magic = ST_MAGIC; h.type = (uint16_t)OBJ_BANK; h.slot = 0; h.seq = 1; h.len = 5000;
    h.crc = st_crc32(buf, 100);
    h.hcrc = st_crc32(&h, offsetof(st_hdr_t, hcrc));
    memcpy(sec, &h, sizeof h);
    memcpy(nor_snap, nor, sizeof nor);
    reset_flash_counters();
    check(bank_v4_load_io(&b, &IO_REAL) == 0 && flash_ops == 0 && memcmp(nor, nor_snap, sizeof nor) == 0,
          "oversized raw OBJ_BANK header (5000 B) rejected by st_size, 0 writes");

    /* Invalid ManifestV4 fields (52 B size) -> factory defaults return 0 (not native, not degraded). */
    for (int t = 0; t < 10; t++) {
        ManifestV4 bad = m0;
        if (t == 0) bad.version = 0x50525305u;
        if (t == 1) bad.bytes = 51;
        if (t == 2) bad.active_set = 2;
        if (t == 3) bad.gen = 0;
        if (t == 4) bad.gen = 0xFFFFFFFFu;
        if (t == 5) bad.extcc[2] = 120;
        if (t == 6) bad.group_gen[0] = 0;
        if (t == 7) bad.group_gen[3] = bad.gen;
        if (t == 8) bad.group_gen[7] = bad.gen + 5;
        if (t == 9) bad.bytes = 0;
        memset(nor, 0xFF, sizeof nor);
        reset_flash_counters();
        seed_obj(OBJ_BANK, &bad, sizeof bad);
        memcpy(nor_snap, nor, sizeof nor);
        reset_flash_counters();
        check(bank_v4_load_io(&b, &IO_REAL) == 0 && flash_ops == 0 && memcmp(nor, nor_snap, sizeof nor) == 0 &&
              !b.degraded && b.group[0].p[0].name[0] == 'G' && patch4_v4_fields_neutral(&b.group[0].p[0]),
              "domain-invalid ManifestV4 rejected to factory defaults, 0 writes");
    }

    /* Build a clean committed native v4 bank with custom CCs and patterned presets. */
    memset(nor, 0xFF, sizeof nor);
    reset_flash_counters();
    bank_v4_load_io(&saved, &IO_REAL);
    for (uint32_t g = 0; g < BANK_GROUPS; g++)
        for (int k = 0; k < GROUP_SLOTS; k++)
            pattern_patch(&saved.group[g].p[k], 31000u + g * 211u + (uint32_t)k * 7u);
    saved.extcc[0] = 9; saved.extcc[1] = 33; saved.extcc[2] = 100; saved.extcc[3] = 119;
    saved.dirty = 1; saved.group_dirty = 0xFFu;
    check(bank_v4_save_io(&saved, &IO_REAL) == 1, "native v4 seed SAVE ok");
    uint8_t nor_v4[0x100000];
    memcpy(nor_v4, nor, sizeof nor);

    check(bank_v4_load_io(&b, &IO_REAL) == 4 && !b.degraded && user_bank_equal(&b, &saved) &&
          b.active_set == saved.active_set, "native v4 baseline loads exact S0 (kind 4)");

    /* A. Per-group corruptions on native v4: 19 modes (incl. every new v4 field out of domain,
     *    v3 size 2208 B, PRG3 magic/version, CRC corruption) -> only that group becomes INIT v4 in RAM. */
    uint32_t aset = saved.active_set;
    for (uint32_t g = 0; g < BANK_GROUPS; g++) {
        uint32_t obj = bank_v4_group_object(aset, g);
        for (int mode = 0; mode < 19; mode++) {
            memcpy(nor, nor_v4, sizeof nor);
            reset_flash_counters();
            uint32_t base = map_prod[obj];
            if (mode == 0) {
                nor[base + 256 + 40] ^= 0x40;
                nor[base + 0x1000u + 256 + 40] ^= 0x40;
            } else {
                GroupObjV4 f;
                check(st_load(obj, &f, sizeof f) == (int)sizeof f, "load active group for forging");
                if (mode == 1) f.h.magic ^= 1u;
                if (mode == 2) f.h.version = 3; /* v3 group format version inside native v4 manifest set */
                if (mode == 3) f.h.group = (uint16_t)((g + 1u) % BANK_GROUPS);
                if (mode == 4) f.h.set = 1u - aset;
                if (mode == 5) f.h.gen = 0x77777777u;
                if (mode == 10) f.h.gen = 0;
                if (mode == 11) f.p[0].g[CUT2_SRC] = O1;
                if (mode == 6) f.p[3].msrc[1][2] = O1;
                if (mode == 7) f.p[15].mdepth[0][0] = 25;
                if (mode == 8) { f.p[0].fx[7] = 101; f.p[1].name[4] = (char)0x01; }
                if (mode == 12) f.p[2].env_vel[1] = 101;
                if (mode == 13) f.p[5].env_key[3] = -101;
                if (mode == 14) f.p[7].lfo_rsrc[0] = O2;
                if (mode == 15) f.p[0].lfo_rsrc[2] = 19;
                if (mode == 16) f.p[4].lfo_rdepth[2] = -101;
                if (mode == 17) f.p[15].amp_vel = 101;
                if (mode == 18) {
                    seed_obj(obj, &f, 2208u); /* v3 object size 2208 B with valid storage CRC */
                } else if (mode == 9) {
                    seed_obj(obj, &f, sizeof f - 1u); /* 2479 B with valid storage CRC */
                } else {
                    seed_obj(obj, &f, sizeof f);
                }
            }
            memcpy(nor_snap, nor, sizeof nor);
            reset_flash_counters();
            int kind = bank_v4_load_io(&b, &IO_REAL);
            int ok_basic = (kind == 4 && flash_ops == 0 && memcmp(nor, nor_snap, sizeof nor) == 0 &&
                            b.degraded == 1 && b.dirty == 1 && !b.migrated &&
                            bank_v4_ram_valid(&b) && (b.group_dirty & (1u << g)));
            check(ok_basic, "bad active v4 group degrades cleanly with 0 flash writes");
            PatchV4 init_p;
            patch_v4_defaults(&init_p);
            int init_ok = 1, others_ok = 1;
            for (int k = 0; k < GROUP_SLOTS; k++)
                if (memcmp(&b.group[g].p[k], &init_p, sizeof init_p) != 0)
                    init_ok = 0;
            for (uint32_t g2 = 0; g2 < BANK_GROUPS; g2++)
                if (g2 != g && memcmp(b.group[g2].p, saved.group[g2].p, sizeof saved.group[g2].p) != 0)
                    others_ok = 0;
            check(init_ok && others_ok && memcmp(b.extcc, saved.extcc, 4) == 0,
                  "only degraded group becomes INIT v4; other 7 groups and extcc intact");

            check(bank_v4_save_io(&b, &IO_REAL) == 1 && !b.degraded && !b.dirty,
                  "SAVE after group degradation repairs and clears flags");
            BankV4 rb;
            check(boot_load(&rb, &nowrite) == 4 && nowrite && !rb.degraded && user_bank_equal(&rb, &b),
                  "reboot after repair SAVE restores repaired native v4 bank byte-exact");
        }
    }

    /* Erased active-set group pair on flash (both A and B 0xFF) -> INIT for that group only. */
    for (uint32_t g = 0; g < BANK_GROUPS; g += 3) {
        memcpy(nor, nor_v4, sizeof nor);
        reset_flash_counters();
        uint32_t base = map_prod[bank_v4_group_object(aset, g)];
        memset(nor + base, 0xFF, 0x2000u);
        PatchV4 init_p;
        patch_v4_defaults(&init_p);
        check(bank_v4_load_io(&b, &IO_REAL) == 4 && b.degraded == 1 && b.dirty == 1 && flash_ops == 0,
              "erased v4 group pair degrades group to INIT without write");
        check(memcmp(&b.group[g].p[0], &init_p, sizeof init_p) == 0, "erased group replaced by INIT v4 defaults");
        for (uint32_t g2 = 0; g2 < BANK_GROUPS; g2++)
            if (g2 != g)
                check(memcmp(b.group[g2].p, saved.group[g2].p, sizeof saved.group[g2].p) == 0,
                      "every other group byte-identical after single group erase");
        check(memcmp(b.extcc, saved.extcc, 4) == 0, "CCs preserved after group erase");
    }

    /* All 8 active groups lost: still native v4 manifest -> all INIT, extcc preserved, dirty, 0 writes. */
    memcpy(nor, nor_v4, sizeof nor);
    reset_flash_counters();
    for (uint32_t g = 0; g < BANK_GROUPS; g++)
        memset(nor + map_prod[bank_v4_group_object(aset, g)], 0xFF, 0x2000u);
    check(bank_v4_load_io(&b, &IO_REAL) == 4 && b.degraded == 1 && b.dirty == 1 && b.group_dirty == 0xFFu &&
          flash_ops == 0 && memcmp(b.extcc, saved.extcc, 4) == 0, "all 8 groups lost -> INIT in RAM, CCs kept, no write");
}

/* ------------------------- 5. SAVE layout, wear and slot 128 ------------------------- */
static void test_save_layout_and_wear(void)
{
    memset(nor, 0xFF, sizeof nor);
    reset_flash_counters();
    uint8_t cal[32];
    for (int i = 0; i < 32; i++)
        cal[i] = (uint8_t)(0x30 + i);
    seed_obj(OBJ_PANEL, cal, sizeof cal);
    uint8_t ble[24];
    for (int i = 0; i < 24; i++)
        ble[i] = (uint8_t)(0xA0 ^ i);
    seed_obj(OBJ_BLE, ble, sizeof ble);
    for (uint32_t a = 0x93000u; a < 0x97000u; a++) nor[a] = (uint8_t)(a * 17u);
    for (uint32_t a = 0xB7000u; a < 0xDC000u; a++) nor[a] = (uint8_t)(a * 31u);
    for (uint32_t a = 0xE7000u; a < 0xFC000u; a++) nor[a] = (uint8_t)(a >> 4);
    for (uint32_t a = 0xFE000u; a < 0xFE800u; a++) nor[a] = 0x77;
    for (uint32_t a = 0xFF000u; a < 0x100000u; a++) nor[a] = 0xA5; /* key_mac never touched */

    BankV1 v1;
    memset(&v1, 0, sizeof v1);
    v1.version = BANK_VERSION_V1;
    Patch fv;
    for (int k = 0; k < 4; k++) {
        factory(&fv, k);
        for (int j = 0; j < 17; j++)
            for (int i = 0; i < 4; i++)
                v1.slot[k].v[j][i] = fv.v[j][i];
    }
    v1.slot[3].v[INDEX][0] = -42;
    Bank vb;
    check(bank_decode(&vb, &v1, sizeof v1) == 2, "v1 wear fixture valid");
    seed_obj(OBJ_BANK, &v1, sizeof v1);
    uint8_t nor_base[0x100000];
    memcpy(nor_base, nor, sizeof nor);

    BankV4 b;
    int nowrite = 0;
    check(boot_load(&b, &nowrite) == 2 && nowrite && b.migrated == 1 && !b.dirty, "v1 boot migration clean");
    check(b.group[0].p[3].v[INDEX][0] == -42, "migrated v1 slot 3 value in RAM");
    check(bank_v4_save_io(&b, &IO_REAL) == 1, "explicit SAVE after migration returns 1");
    reset_flash_counters();
    check(bank_v4_save_io(&b, &IO_REAL) == 0 && flash_ops == 0, "clean SAVE = 0 return, 0 flash ops");

    memcpy(nor, nor_base, sizeof nor);
    reset_flash_counters();
    check(boot_load(&b, &nowrite) == 2 && nowrite, "fresh v1 boot for wear measurement");
    memcpy(nor_snap, nor, sizeof nor);
    reset_flash_counters();
    long er0 = erase_ops, pr0 = prog_ops, op0 = flash_ops;
    check(bank_v4_save_io(&b, &IO_REAL) == 1, "explicit migration SAVE returns 1");
    long d_er = erase_ops - er0, d_pr = prog_ops - pr0, d_ops = flash_ops - op0;
    printf("migration SAVE wear (v4 2480 B groups): erases=%ld programs=%ld total=%ld\n", d_er, d_pr, d_ops);
    check(d_er == 9 && d_pr == 90 && d_ops == 99, "first migration SAVE = 9 erases + 90 programs = 99 ops");
    check(b.active_set == 1, "first migration SAVE committed into set 1");
    check(memcmp(nor + 0xFC000u, nor_snap + 0xFC000u, 0x1000u) == 0,
          "legacy v1 copy A at 0xFC000 byte-identical after first v4 SAVE");
    check(memcmp(nor + 0xFD000u, nor_snap + 0xFD000u, 0x1000u) != 0,
          "manifest written to OBJ_BANK copy B (0xFD000)");
    check(memcmp(nor + 0x97000u, nor_snap + 0x97000u, 0x10000u) == 0,
          "set 0 group pairs (0x97000..0xA6FFF) untouched on first migration SAVE");
    for (int g = 0; g < 8; g++)
        check(memcmp(nor + 0xA7000u + 0x2000u * g, nor_snap + 0xA7000u + 0x2000u * g, 0x1000u) != 0,
              "set 1 group copy A sector changed");
    check(non_group_sectors_untouched(nor_snap, nor), "calibration, BLE, key_mac and all non-store sectors untouched");

    BankV4 back;
    check(boot_load(&back, &nowrite) == 4 && nowrite && !back.degraded && user_bank_equal(&back, &b),
          "reboot after migration SAVE restores all 128 presets and CCs (native v4), 0 writes");

    /* Edit slots across different groups INCLUDING slot 127 (index 127, preset 128) and v4 fields. */
    b.group[0].p[0].v[MIX][0] = 66;
    bank_v4_touch_group(&b, 0);
    b.group[7].p[15].v[INDEX][2] = -77; /* preset 128 */
    b.group[7].p[15].name[0] = 'Z';
    b.group[7].p[15].env_vel[0] = -100;
    b.group[7].p[15].env_key[3] = 99;
    b.group[7].p[15].lfo_rsrc[0] = KEY;
    b.group[7].p[15].lfo_rdepth[0] = -88;
    b.group[7].p[15].amp_vel = 12;
    bank_v4_touch_group(&b, 7);
    b.group[3].p[5].fx[3] = 55;
    bank_v4_touch_group(&b, 3);
    check(bank_v4_save_io(&b, &IO_REAL) == 1, "SAVE #2 populates set 0");
    BankV4 rb2;
    check(boot_load(&rb2, &nowrite) == 4 && nowrite && user_bank_equal(&rb2, &b) &&
          rb2.group[7].p[15].v[INDEX][2] == -77 && rb2.group[7].p[15].name[0] == 'Z' &&
          rb2.group[7].p[15].env_vel[0] == -100 && rb2.group[7].p[15].env_key[3] == 99 &&
          rb2.group[7].p[15].lfo_rsrc[0] == KEY && rb2.group[7].p[15].lfo_rdepth[0] == -88 &&
          rb2.group[7].p[15].amp_vel == 12,
          "reboot after SAVE #2 restores slot 128 v3+v4 edits and all presets");

    /* In-session warm cache `b`: SAVE #1 wrote set 1 (tags 1..8), SAVE #2 wrote set 0 with groups {0,3,7} edited.
     * So set 0 is synced with RAM tags, and set 1 lags on groups {0, 3, 7}. */
    b.group[4].p[1].v[MIX][0] = 13;
    bank_v4_touch_group(&b, 4); /* dirty group {4}; target of SAVE #3 is set 1 -> {4} dirty + {0,3,7} lagging = 4 groups */
    memcpy(nor_snap, nor, sizeof nor);
    reset_flash_counters();
    n_saved_objs = 0;
    check(bank_v4_save_io(&b, &IO_LOG) == 1, "SAVE #3 to set 1 returns 1");
    {
        const uint32_t exp3[] = {11u, 14u, 15u, 18u, 0u};
        expect_saved_objs(exp3, 5, "SAVE #3 writes lagging+dirty groups in order then manifest LAST");
    }
    check(flash_ops == 51 && erase_ops == 5 && prog_ops == 46,
          "4 groups + manifest = 5 erases + 46 programs = 51 ops");

    b.group[5].p[15].v[PM_MOD][0] = 44;
    b.group[5].p[15].v[PM_MOD_SRC][0] = KEY;
    bank_v4_touch_group(&b, 5);
    uint32_t t4 = 1u - b.active_set;
    uint32_t exp4[] = {bank_v4_group_object(t4, 4), bank_v4_group_object(t4, 5), 0u};
    n_saved_objs = 0;
    check(bank_v4_save_io(&b, &IO_LOG) == 1, "SAVE #4 sync of group 4 + dirty group 5 returns 1");
    expect_saved_objs(exp4, 3, "SAVE #4 writes group 4 then group 5 then manifest LAST");
    b.extcc[1] = 77;
    bank_v4_touch_cc(&b);
    uint32_t grp5_target_obj = bank_v4_group_object(1u - b.active_set, 5);
    n_saved_objs = 0;
    check(bank_v4_save_io(&b, &IO_LOG) == 1, "CC edit with one lagging group still syncs that group first");
    {
        const uint32_t exp5_ok[] = {grp5_target_obj, 0u};
        expect_saved_objs(exp5_ok, 2, "CC edit syncs lagging group 5 of target set then manifest");
    }
    b.group[6].p[0].v[MIX][0] = 51;
    bank_v4_touch_group(&b, 6);
    uint32_t target_grp_obj = bank_v4_group_object(1u - b.active_set, 6);
    memcpy(nor_snap, nor, sizeof nor);
    n_saved_objs = 0;
    er0 = erase_ops; pr0 = prog_ops; op0 = flash_ops;
    check(bank_v4_save_io(&b, &IO_LOG) == 1, "1 dirty group SAVE returns 1");
    {
        const uint32_t exp1g[] = {target_grp_obj, 0u};
        expect_saved_objs(exp1g, 2, "1 dirty group SAVE writes exactly 1 group object then OBJ_BANK");
    }
    check(erase_ops - er0 == 2 && prog_ops - pr0 == 13 && flash_ops - op0 == 15,
          "1 dirty group SAVE = 2 erases + 13 programs = 15 ops");
    uint32_t changed = 0;
    for (uint32_t s = 0; s < 0x100000u; s += 0x1000u)
        if (memcmp(nor + s, nor_snap + s, 0x1000u) != 0) {
            changed++;
            check(s == map_prod[target_grp_obj] || s == map_prod[target_grp_obj] + 0x1000u ||
                  s == map_prod[OBJ_BANK] || s == map_prod[OBJ_BANK] + 0x1000u,
                  "1 dirty group SAVE touched only group 6 target pair and OBJ_BANK pair");
        }
    check(changed == 2, "1 dirty group SAVE changed exactly 2 sectors");

    b.extcc[1] = 78;
    bank_v4_touch_cc(&b);
    check(bank_v4_save_io(&b, &IO_REAL) == 1, "CC sync pass brings set 1 group 6 tag level");
    b.extcc[1] = 79;
    bank_v4_touch_cc(&b);
    memcpy(nor_snap, nor, sizeof nor);
    reset_flash_counters();
    n_saved_objs = 0;
    er0 = erase_ops; pr0 = prog_ops; op0 = flash_ops;
    check(bank_v4_save_io(&b, &IO_LOG) == 1, "CC-only SAVE returns 1");
    {
        const uint32_t expcc[] = {0u};
        expect_saved_objs(expcc, 1, "pure CC SAVE writes ONLY OBJ_BANK manifest (0 group objects)");
    }
    check(erase_ops - er0 == 1 && prog_ops - pr0 == 2 && flash_ops - op0 == 3,
          "CC-only SAVE = 1 erase + 2 programs = 3 ops (manifest only, zero group writes)");
    uint32_t cc_sectors = 0;
    for (uint32_t s = 0; s < 0x100000u; s += 0x1000u)
        if (memcmp(nor + s, nor_snap + s, 0x1000u) != 0)
            cc_sectors++;
    check(cc_sectors == 1, "CC-only SAVE changes exactly 1 flash sector");
    check(boot_load(&back, &nowrite) == 4 && nowrite && back.extcc[1] == 79 && user_bank_equal(&back, &b),
          "reboot after CC-only SAVE preserves all 128 presets and new CC");

    /* Wraparound / gen_alloc exhaustion reseed paths. */
    b.gen_alloc = 0xFFFFFFFEu;
    bank_v4_touch_group(&b, 6); /* bank4_alloc_tag reseeds inside touch */
    check(b.gen_alloc == 10u && b.group_gen[6] == 9u, "touch_group reseeds near 0xFFFFFFFE");
    check(bank_v4_save_io(&b, &IO_REAL) == 1 && boot_load(&back, &nowrite) == 4 && nowrite &&
          user_bank_equal(&back, &b), "SAVE/reload after touch reseed works");
    b.group[1].p[1].v[MIX][0] = 31;
    bank_v4_touch_group(&b, 1);
    b.gen_alloc = 0xFFFFFFFFu;
    check(bank_v4_save_io(&b, &IO_REAL) == 1 && boot_load(&back, &nowrite) == 4 && nowrite &&
          user_bank_equal(&back, &b) && back.group[1].p[1].v[MIX][0] == 31,
          "SAVE with gen_alloc overflow reseeds all group tags and persists");
}

/* ------------------------- 6. Exhaustive partial SAVE sweeps ------------------------- */
static uint8_t nor_s1[0x100000];
static uint8_t nor_s0_buf[0x100000];
static BankV4 sw_s1, sw_boot, sw_re, sw_tmp, s0_boot, edit_bank, sess_bank;

typedef struct { long cut_cases, fail_cases, recoveries; } SweepStats;

static void run_sweep(const char *name, const uint8_t *nor_s0, const BankV4 *b_s0_boot,
                      int s0_kind, const BankV4 *b_edit, long expected_clean_ops, SweepStats *st,
                      int active_v3_set)
{
    memcpy(nor, nor_s0, sizeof nor);
    reset_flash_counters();
    sw_tmp = *b_edit;
    check(bank_v4_save_io(&sw_tmp, &IO_REAL) == 1, "sweep reference clean SAVE returns 1");
    long total_ops = flash_ops;
    check(expected_clean_ops < 0 || total_ops == expected_clean_ops, "sweep clean op count matches expectation");
    memcpy(nor_s1, nor, sizeof nor);
    int nowrite = 0;
    check(boot_load(&sw_s1, &nowrite) == 4 && nowrite && !sw_s1.degraded &&
          bank_v4_ram_valid(&sw_s1) && user_bank_equal(&sw_s1, b_edit),
          "clean reference S1 loads identically as native v4 after reboot");
    check(!user_bank_equal(&sw_s1, b_s0_boot), "S0 and S1 user data differ in sweep");

    uint32_t v3_base = active_v3_set == 1 ? 0xA7000u : 0x97000u;
    long cut_s0 = 0, cut_s1 = 0;
    for (long cut = 1; cut <= total_ops + 1; cut++) {
        memcpy(nor, nor_s0, sizeof nor);
        reset_flash_counters();
        cut_at = cut;
        sw_tmp = *b_edit;
        int rc = bank_v4_save_io(&sw_tmp, &IO_REAL);
        int did_cut = cut_reached;
        cut_at = 0; cut_reached = 0;
        if (cut <= total_ops) {
            check(did_cut && rc < 0, "power cut at op <= total_ops makes SAVE report failure");
            check(user_bank_equal(&sw_tmp, b_edit) && (sw_tmp.dirty || sw_tmp.migrated) &&
                  bank_v4_ram_valid(&sw_tmp), "cut SAVE keeps RAM edits and dirty/migrated flag");
        }
        check(non_group_sectors_untouched(nor_s0, nor), "power cut never touches non-group/BANK/CAL/BLE sectors");
        if (active_v3_set >= 0)
            check(memcmp(nor + v3_base, nor_s0 + v3_base, 0x10000u) == 0,
                  "v3 migration SAVE cut never writes the active v3 group set");

        int kind = boot_load(&sw_boot, &nowrite);
        check(nowrite && bank_v4_ram_valid(&sw_boot) && !sw_boot.degraded,
              "boot after power cut never writes flash, never partially degrades bank");
        if (cut <= total_ops) {
            if (user_bank_equal(&sw_boot, b_s0_boot)) cut_s0++;
            check(user_bank_equal(&sw_boot, b_s0_boot) && kind == s0_kind,
                  "boot after cut before manifest commit loads exact S0 and old format kind (no S0/S1 mix)");
        } else {
            if (user_bank_equal(&sw_boot, &sw_s1)) cut_s1++;
            check(user_bank_equal(&sw_boot, &sw_s1) && kind == 4,
                  "boot past manifest commit loads S1 exactly as native v4");
        }
        apply_target_edit(&sw_boot, b_edit);
        int rrc = bank_v4_save_io(&sw_boot, &IO_REAL);
        check(rrc == (cut <= total_ops ? 1 : 0),
              cut <= total_ops ? "SAVE after power-cut recovery succeeds" : "uncut run already committed S1: clean SAVE returns 0");
        check(boot_load(&sw_re, &nowrite) == 4 && nowrite && !sw_re.degraded &&
              user_bank_equal(&sw_re, b_edit), "reboot after recovery SAVE holds full S1");
        st->recoveries++;
    }
    check(cut_s0 == total_ops && cut_s1 == 1, "cut sweep: every cut loads S0, uncut run loads S1");

    for (long fail = 1; fail <= total_ops; fail++) {
        memcpy(nor, nor_s0, sizeof nor);
        reset_flash_counters();
        fail_at = fail;
        sw_tmp = *b_edit;
        int rc = bank_v4_save_io(&sw_tmp, &IO_REAL);
        fail_at = 0;
        check(rc < 0, "injected flash I/O failure makes SAVE return error");
        check(flash_ops == fail, "SAVE aborts immediately on failed flash op (no extra flash ops)");
        check(user_bank_equal(&sw_tmp, b_edit) && (sw_tmp.dirty || sw_tmp.migrated) &&
              bank_v4_ram_valid(&sw_tmp), "failed SAVE preserves RAM edits and dirty flag");
        check(non_group_sectors_untouched(nor_s0, nor), "failed SAVE leaves non-group/BANK/CAL/BLE sectors untouched");
        if (active_v3_set >= 0)
            check(memcmp(nor + v3_base, nor_s0 + v3_base, 0x10000u) == 0,
                  "v3 migration SAVE write error never touches the active v3 group set");

        check(boot_load(&sw_boot, &nowrite) == s0_kind && nowrite && !sw_boot.degraded &&
              bank_v4_ram_valid(&sw_boot) && user_bank_equal(&sw_boot, b_s0_boot),
              "reboot after failed SAVE loads previous S0 exactly");

        check(bank_v4_save_io(&sw_tmp, &IO_REAL) == 1, "in-session SAVE retry after failure succeeds");
        check(boot_load(&sw_re, &nowrite) == 4 && nowrite && !sw_re.degraded &&
              user_bank_equal(&sw_re, b_edit), "reboot after in-session retry loads S1");

        apply_target_edit(&sw_boot, b_edit);
        check(bank_v4_save_io(&sw_boot, &IO_REAL) == 1, "SAVE after reboot from failed-SAVE flash succeeds");
        check(boot_load(&sw_re, &nowrite) == 4 && nowrite && !sw_re.degraded &&
              user_bank_equal(&sw_re, b_edit), "reboot after post-reboot retry loads S1");
        st->recoveries += 2;
        st->fail_cases++;
    }
    st->cut_cases += total_ops + 1;
    printf("sweep %-24s clean_ops=%ld cut_runs=%ld fail_runs=%ld ok (S0=%ld, S1=%ld)\n",
           name, total_ops, total_ops + 1, total_ops, cut_s0, cut_s1);
}

static void test_partial_save_sweeps(SweepStats *tot)
{
    /* S_A: legacy v1 in OBJ_BANK -> first v4 SAVE interrupted at every flash op. */
    memset(nor, 0xFF, sizeof nor);
    reset_flash_counters();
    uint8_t cal[32];
    for (int i = 0; i < 32; i++) cal[i] = (uint8_t)(0x50 + i);
    seed_obj(OBJ_PANEL, cal, sizeof cal);
    seed_obj(OBJ_BLE, cal, sizeof cal);
    BankV1 v1;
    memset(&v1, 0, sizeof v1);
    v1.version = BANK_VERSION_V1;
    Patch fv;
    for (int k = 0; k < 4; k++) {
        factory(&fv, k);
        for (int j = 0; j < 17; j++)
            for (int i = 0; i < 4; i++)
                v1.slot[k].v[j][i] = fv.v[j][i];
    }
    v1.slot[0].v[MIX][0] = 55;
    Bank tmp_bank;
    check(bank_decode(&tmp_bank, &v1, sizeof v1) == 2, "sweep v1 fixture valid");
    seed_obj(OBJ_BANK, &v1, sizeof v1);
    memcpy(nor_s0_buf, nor, sizeof nor);
    int s0_kind = boot_load(&s0_boot, NULL);
    edit_bank = s0_boot;
    edit_bank.group[0].p[0].v[MIX][0] = 88;
    bank_v4_touch_group(&edit_bank, 0);
    edit_bank.group[7].p[15].v[INDEX][1] = -50; /* slot 128 also edited during first migration SAVE */
    edit_bank.group[7].p[15].amp_vel = 22;
    bank_v4_touch_group(&edit_bank, 7);
    run_sweep("legacy-v1-first-save", nor_s0_buf, &s0_boot, s0_kind, &edit_bank, 99, tot, -1);

    /* S_B: legacy v2 in OBJ_BANK with custom CCs -> first v4 SAVE. */
    memset(nor, 0xFF, sizeof nor);
    reset_flash_counters();
    Bank v2;
    bank_defaults(&v2);
    v2.slot[1].v[INDEX][0] = 41;
    v2.extcc[0] = 14; v2.extcc[3] = 119;
    seed_obj(OBJ_BANK, &v2, sizeof v2);
    memcpy(nor_s0_buf, nor, sizeof nor);
    s0_kind = boot_load(&s0_boot, NULL);
    edit_bank = s0_boot;
    edit_bank.group[0].p[1].fx[FX_CH_MIX] = 33;
    edit_bank.extcc[2] = 70;
    bank_v4_touch_group(&edit_bank, 0);
    bank_v4_touch_cc(&edit_bank);
    run_sweep("legacy-v2-first-save", nor_s0_buf, &s0_boot, s0_kind, &edit_bank, 99, tot, -1);

    /* S_C: cold native v4 S0 committed once, all 8 groups (incl. v4 fields) + CC changed. */
    memset(nor, 0xFF, sizeof nor);
    reset_flash_counters();
    bank_v4_load_io(&sess_bank, &IO_REAL);
    for (uint32_t g = 0; g < BANK_GROUPS; g++)
        for (int k = 0; k < GROUP_SLOTS; k++)
            pattern_patch(&sess_bank.group[g].p[k], 1000u + g * 501u + (uint32_t)k * 13u);
    sess_bank.extcc[0] = 7; sess_bank.extcc[3] = 118;
    sess_bank.dirty = 1; sess_bank.group_dirty = 0xFFu;
    check(bank_v4_save_io(&sess_bank, &IO_REAL) == 1, "S_C setup first native v4 save");
    memcpy(nor_s0_buf, nor, sizeof nor);
    s0_kind = boot_load(&s0_boot, NULL);
    edit_bank = s0_boot;
    for (uint32_t g = 0; g < BANK_GROUPS; g++)
        for (int k = 0; k < GROUP_SLOTS; k++)
            pattern_patch(&edit_bank.group[g].p[k], 50000u + g * 733u + (uint32_t)k * 29u);
    edit_bank.extcc[1] = 91;
    for (uint32_t g = 0; g < BANK_GROUPS; g++)
        bank_v4_touch_group(&edit_bank, g);
    bank_v4_touch_cc(&edit_bank);
    run_sweep("cold-v4-all-groups", nor_s0_buf, &s0_boot, s0_kind, &edit_bank, 99, tot, -1);

    /* S_D: warm session, target set 1 has group 2 lagging; dirty 2 more groups -> {0,2,7} = 3 groups + manifest = 39 ops. */
    memset(nor, 0xFF, sizeof nor);
    reset_flash_counters();
    bank_v4_load_io(&sess_bank, &IO_REAL);
    sess_bank.dirty = 1; sess_bank.group_dirty = 0xFFu;
    check(bank_v4_save_io(&sess_bank, &IO_REAL) == 1, "warm setup SAVE 1 (set 1)");
    pattern_patch(&sess_bank.group[2].p[1], 99999u);
    bank_v4_touch_group(&sess_bank, 2);
    check(bank_v4_save_io(&sess_bank, &IO_REAL) == 1, "warm setup SAVE 2 (set 0, leaves group 2 lagging on set 1)");
    edit_bank = sess_bank;
    pattern_patch(&edit_bank.group[0].p[0], 70001u); bank_v4_touch_group(&edit_bank, 0);
    pattern_patch(&edit_bank.group[7].p[15], 90001u); bank_v4_touch_group(&edit_bank, 7); /* slot 128 */
    memcpy(nor_s0_buf, nor, sizeof nor);
    s0_kind = boot_load(&s0_boot, NULL);
    run_sweep("warm-dirty-lagging", nor_s0_buf, &s0_boot, s0_kind, &edit_bank, 39, tot, -1);

    /* S_E: warm session with BOTH sets fully synced -> edit group 6 only -> 1 group + manifest = 15 ops. */
    memset(nor, 0xFF, sizeof nor);
    reset_flash_counters();
    bank_v4_load_io(&sess_bank, &IO_REAL);
    sess_bank.dirty = 1; sess_bank.group_dirty = 0xFFu;
    check(bank_v4_save_io(&sess_bank, &IO_REAL) == 1, "sync setup SAVE A (set 1)");
    sess_bank.extcc[0] = 45;
    bank_v4_touch_cc(&sess_bank);
    check(bank_v4_save_io(&sess_bank, &IO_REAL) == 1, "sync setup SAVE B (set 0): both flash_gen caches synced");
    memcpy(nor_s0_buf, nor, sizeof nor);
    s0_kind = boot_load(&s0_boot, NULL);
    sess_bank.group[6].p[7].v[MIX][0] = 61;
    bank_v4_touch_group(&sess_bank, 6);
    run_sweep("warm-1-group", nor_s0_buf, &s0_boot, s0_kind, &sess_bank, 15, tot, -1);

    /* S_F: continue session until BOTH sets are fully synced again, then pure CC -> 3 ops. */
    memcpy(nor, nor_s0_buf, sizeof nor);
    sess_bank.dirty = 1;
    check(bank_v4_save_io(&sess_bank, &IO_REAL) == 1, "sync pass to set 1 writes group 6");
    sess_bank.extcc[0] = 46;
    bank_v4_touch_cc(&sess_bank);
    check(bank_v4_save_io(&sess_bank, &IO_REAL) == 1, "sync pass to set 0 syncs lagging group 6 there");
    memcpy(nor_s0_buf, nor, sizeof nor);
    s0_kind = boot_load(&s0_boot, NULL);
    sess_bank.extcc[0] = 47;
    bank_v4_touch_cc(&sess_bank);
    run_sweep("warm-pure-cc", nor_s0_buf, &s0_boot, s0_kind, &sess_bank, 3, tot, -1);

    /* S_G / S_H: native v3 S0 on flash with active_set = 0 AND active_set = 1, both v3 sets populated,
     * converted to v4 on first SAVE with concurrent edits. Every cut before manifest commit must
     * boot back exact v3 S0 (kind 3, migrated=1, 0 degraded groups, all 128 v3 patches + CCs),
     * and every cut after commit must boot native v4 S1 (kind 4). */
    for (uint32_t aset = 0; aset < 2; aset++) {
        seed_native_v3_bank(aset);
        memcpy(nor_s0_buf, nor, sizeof nor);
        s0_kind = boot_load(&s0_boot, NULL);
        check(s0_kind == 3 && s0_boot.active_set == aset && !s0_boot.degraded,
              "v3 sweep S0 boots as clean v3 migration with expected active_set");
        edit_bank = s0_boot;
        edit_bank.group[0].p[3].env_vel[2] = -77;
        edit_bank.group[0].p[3].lfo_rsrc[1] = L3;
        edit_bank.group[0].p[3].lfo_rdepth[1] = 91;
        edit_bank.group[0].p[3].amp_vel = 15;
        bank_v4_touch_group(&edit_bank, 0);
        edit_bank.group[7].p[15].env_key[0] = 64;
        edit_bank.group[7].p[15].lfo_rsrc[0] = X2;
        edit_bank.group[7].p[15].lfo_rdepth[0] = -50;
        edit_bank.group[7].p[15].amp_vel = 73;
        edit_bank.group[7].p[15].v[INDEX][0] = 33;
        bank_v4_touch_group(&edit_bank, 7); /* slot 128 */
        edit_bank.extcc[2] = 88;
        bank_v4_touch_cc(&edit_bank);
        run_sweep(aset == 0 ? "v3-aset0-first-save" : "v3-aset1-first-save",
                  nor_s0_buf, &s0_boot, 3, &edit_bank, 99, tot, (int)aset);
    }
}

/* Every return path of bank_v4_load_io must initialize every byte of BankV4
 * deterministically (load has no blanket memset): 0x00 vs 0xFF prefill -> identical struct. */
static void check_load_pair_deterministic(const char *what)
{
    static BankV4 la, lb;
    memset(&la, 0x00, sizeof la);
    memset(&lb, 0xFF, sizeof lb);
    int ka = bank_v4_load_io(&la, &IO_REAL);
    int kb = bank_v4_load_io(&lb, &IO_REAL);
    check(ka == kb && ka >= 0 && memcmp(&la, &lb, sizeof la) == 0, what);
}

static void test_load_full_struct_deterministic(void)
{
    memset(nor, 0xFF, sizeof nor);
    reset_flash_counters();
    check_load_pair_deterministic("factory load initializes every BankV4 byte deterministically");

    BankV1 v1;
    memset(&v1, 0, sizeof v1);
    v1.version = BANK_VERSION_V1;
    Patch f;
    for (int k = 0; k < 4; k++) {
        factory(&f, k);
        for (int j = 0; j < 17; j++)
            for (int i = 0; i < 4; i++) v1.slot[k].v[j][i] = f.v[j][i];
    }
    memset(nor, 0xFF, sizeof nor);
    reset_flash_counters();
    seed_obj(OBJ_BANK, &v1, sizeof v1);
    check_load_pair_deterministic("v1 migration load initializes every BankV4 byte deterministically");

    Bank v2;
    bank_defaults(&v2);
    memset(nor, 0xFF, sizeof nor);
    reset_flash_counters();
    seed_obj(OBJ_BANK, &v2, sizeof v2);
    check_load_pair_deterministic("v2 migration load initializes every BankV4 byte deterministically");

    for (uint32_t aset = 0; aset < 2; aset++) {
        seed_native_v3_bank(aset);
        check_load_pair_deterministic("clean v3 migration load initializes every BankV4 byte deterministically");
        uint32_t obj = bank_v4_group_object(aset, 3);
        seed_obj(obj, &v2, sizeof v2); /* wrong size 396 on active v3 group 3 -> degraded */
        check_load_pair_deterministic("degraded v3 migration load initializes every BankV4 byte deterministically");
    }

    memset(nor, 0xFF, sizeof nor);
    reset_flash_counters();
    BankV4 seed;
    bank_v4_load_io(&seed, &IO_REAL);
    seed.dirty = 1;
    check(bank_v4_save_io(&seed, &IO_REAL) == 1, "determinism native v4 seed SAVE");
    check_load_pair_deterministic("native v4 load initializes every BankV4 byte deterministically");
    uint32_t bad_obj = bank_v4_group_object(seed.active_set, 5);
    seed_obj(bad_obj, &v2, sizeof v2); /* wrong size on native v4 active group -> degraded */
    check_load_pair_deterministic("degraded native v4 load initializes every BankV4 byte deterministically");
}

int main(void)
{
    SweepStats sw = {0, 0, 0};
    test_sizes_and_map();
    test_defaults_and_independence();
    test_domains_exhaustive();
    test_migration_and_render();
    test_v3_migration_targeted();
    test_corruption_and_sizes();
    test_save_layout_and_wear();
    test_partial_save_sweeps(&sw);
    test_load_full_struct_deterministic();
    printf("bank3 totals: checks=%ld failures=%ld power_cut_cases=%ld write_error_cases=%ld recoveries=%ld\n",
           checks, failures, sw.cut_cases, sw.fail_cases, sw.recoveries);
    if (failures) {
        printf("BANK3 PRODUCTION FAIL\n");
        return 1;
    }
    printf("BANK3 PRODUCTION PASS\n");
    return 0;
}
