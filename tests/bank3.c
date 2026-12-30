/* PRISME 03 lot 11 — production v3 bank model, migration and transactional store tests.
 *
 * Exercises the PRODUCTION functions in prisme/engine.c (bank_v3_load_io, bank_v3_save_io,
 * bank_v3_touch_group, bank_v3_touch_cc, patch_v3_valid, factory_v3, patch_v3_defaults,
 * engine_init_v3, engine_set_v3) and the PRODUCTION APP_STORE_MAP / OBJ_* identifiers from
 * prisme/app.h against the UNMODIFIED fm1-base device/storage.c (A/B pairs, seq selection,
 * commit header last, readback CRC) on a simulated 1 MiB SPI NOR with erase-before-write,
 * <=256 B page-boundary enforcement, FL_STORE_OK windows, power-cut and write-error injection.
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
static int boot_load(BankV3 *b, int *no_write_ok)
{
    memcpy(nor_snap, nor, sizeof nor);
    memset(st_buf, 0xA5, sizeof st_buf);
    long ops_before = flash_ops;
    int kind = bank_v3_load_io(b, &IO_REAL);
    if (no_write_ok)
        *no_write_ok = (memcmp(nor, nor_snap, sizeof nor) == 0) && (flash_ops == ops_before);
    return kind;
}

static int user_bank_equal(const BankV3 *a, const BankV3 *b)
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

static void pattern_patch(PatchV3 *p, uint32_t seed)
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
        printf("internal error: pattern_patch invalid seed=%u\n", seed);
        abort();
    }
}

/* Apply deterministic S1 edits onto any base bank (idempotent relative to a given S0). */
static void apply_target_edit(BankV3 *dst, const BankV3 *target_user)
{
    for (uint32_t g = 0; g < BANK_GROUPS; g++) {
        int changed = memcmp(dst->group[g].p, target_user->group[g].p, sizeof dst->group[g].p) != 0;
        memcpy(dst->group[g].p, target_user->group[g].p, sizeof dst->group[g].p);
        if (changed)
            bank_v3_touch_group(dst, g);
    }
    int same_cc = memcmp(dst->extcc, target_user->extcc, 4) == 0;
    memcpy(dst->extcc, target_user->extcc, 4);
    if (!same_cc)
        bank_v3_touch_cc(dst);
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
        /* PRISME v3 policy: packed group pairs below 0xDC000, OBJ_BANK in FL_GLOB */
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

/* Independent field oracle for PatchV3 domain (not calling patch_valid). */
static int oracle_patch_valid(const PatchV3 *p)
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

/* ------------------------- 1. Sizes, offsets, map ------------------------- */
static void test_sizes_and_map(void)
{
    _Static_assert(offsetof(BankV3, group[0].p[0]) == 16, "group 0 p[0] at byte 16");
    _Static_assert(offsetof(BankV3, group[0].p[15]) == 16 + 15 * 137, "p[15] offset");
    _Static_assert(offsetof(BankV3, group[7].p[15]) == 7 * 2208 + 16 + 15 * 137, "slot 127 group/p offset");
    _Static_assert(offsetof(BankV3, manifest_gen) == 17664, "manifest_gen offset");
    _Static_assert(offsetof(BankV3, active_set) == 17772 && offsetof(BankV3, dirty) == 17773 &&
                   offsetof(BankV3, migrated) == 17774 && offsetof(BankV3, degraded) == 17775 &&
                   offsetof(BankV3, group_dirty) == 17776, "BankV3 flag offsets");
    _Static_assert(BANK_VERSION_V1 == 0x50525301u && BANK_VERSION_V2 == 0x50525302u &&
                   BANK_VERSION_V3 == 0x50525303u && BANK_VERSION == 0x50525302u,
                   "explicit v1/v2/v3 version constants, BANK_VERSION kept v2 for legacy helpers");

    uint32_t map[OBJ_NOBJ];
    memcpy(map, map_prod, sizeof map);
    check(map_pairwise_valid(map), "production APP_STORE_MAP passes pairwise/region/historical check");
    check(OBJ_BANK == 0 && OBJ_PANEL == 1 && OBJ_BLE == 2 && OBJ_GRP0 == 3 && OBJ_GRP15 == 18 &&
          OBJ_NOBJ == 19, "object IDs: 0/1/2 historical, 3..18 groups, OBJ_NOBJ=19");
    check(bank_v3_group_object(0, 0) == 3 && bank_v3_group_object(0, 7) == 10 &&
          bank_v3_group_object(1, 0) == 11 && bank_v3_group_object(1, 7) == 18,
          "bank_v3_group_object mapping 3..18");
    for (uint32_t g = 0; g < BANK_GROUPS; g++) {
        uint32_t o0 = bank_v3_group_object(0, g), o1 = bank_v3_group_object(1, g);
        check(map_prod[o0] == 0x97000u + 0x2000u * g && map_prod[o1] == 0xA7000u + 0x2000u * g,
              "group pair addresses match docs/budget-v3.md map");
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
    printf("sizes: PatchV3=%zu GroupObj=%zu ManifestV3=%zu BankV3=%zu PLAT_STORE_MAX=%u\n",
           sizeof(PatchV3), sizeof(GroupObj), sizeof(ManifestV3), sizeof(BankV3), (unsigned)PLAT_STORE_MAX);
}

/* ------------------------- 2. Defaults, independence, domains ------------------------- */
static void test_defaults_and_independence(void)
{
    static const char *const fnames[4] = {"GLASS   ", "FLINT   ", "MIST    ", "SINE    "};
    for (int s = 0; s < BANK_SLOTS; s++) {
        PatchV3 p;
        factory_v3(&p, s);
        check(patch_v3_valid(&p) && oracle_patch_valid(&p), "factory_v3 slot valid for all 0..127");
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
                check(p.msrc[r][i] == 0 && p.mdepth[r][i] == 0, "new routes default OFF (src 0, depth 0)");
        static const int8_t fx0[FX_PARAMS] = {20, 25, 50, 0, 50, 40, 50, 0};
        check(memcmp(p.fx, fx0, FX_PARAMS) == 0, "FX defaults with both mixes 0");
    }

    /* Empty flash load: 001..004 factory, 005..128 INIT, zero writes. */
    memset(nor, 0xFF, sizeof nor);
    reset_flash_counters();
    BankV3 b;
    int nowrite = 0;
    check(bank_v3_load_io(&b, &IO_REAL) == 0 && !b.dirty && !b.migrated && !b.degraded,
          "empty store loads factory/INIT defaults with clean flags");
    check(bank_v3_ram_valid(&b) && boot_load(&b, &nowrite) == 0 && nowrite, "empty boot writes nothing");

    BankV3 ref = b;
    /* Edit slot 4 (005 INIT) and slot 127 (128 INIT): all other 126 slots untouched. */
    pattern_patch(&b.group[0].p[4], 4242u);
    pattern_patch(&b.group[7].p[15], 9999u);
    check(bank_v3_ram_valid(&b), "edited slot 4 and slot 127 keep BankV3 valid");
    int diffs = 0;
    for (int s = 0; s < BANK_SLOTS; s++) {
        const PatchV3 *pa = &b.group[s / 16].p[s % 16];
        const PatchV3 *pb = &ref.group[s / 16].p[s % 16];
        if (memcmp(pa, pb, sizeof *pa) != 0)
            diffs++;
    }
    check(diffs == 2, "128 INIT slots independent: editing 2 leaves exactly the other 126 untouched");

    /* Verify audio render works on INIT and slot 127 through production engine_set_v3. */
    Patch pv;
    memcpy(&pv, &b.group[7].p[15], sizeof pv);
    engine_init_v3(&b.group[7].p[15]);
    engine_note(0, 60, 110);
    int32_t lr[2 * 128];
    uint64_t acc = 0;
    for (int i = 0; i < 20; i++) {
        engine_render(lr, 128, 4096);
        for (int k = 0; k < 256; k++)
            acc |= (uint64_t)lr[k];
    }
    engine_stop();
    check(acc != 0, "INIT slot 128 renders non-zero audio through engine_set/init_v3");
    (void)pv;
}

static void test_domains_exhaustive(void)
{
    PatchV3 p;
    patch_v3_defaults(&p);
    /* Every v[PARAMS][4] and g[GLOBALS] byte position across all 256 values. */
    for (int j = 0; j < PARAMS; j++)
        for (int i = 0; i < 4; i++)
            for (int b = 0; b < 256; b++) {
                patch_v3_defaults(&p);
                p.v[j][i] = (int8_t)b;
                check(patch_v3_valid(&p) == oracle_patch_valid(&p), "v[j][i] exhaustive domain matches oracle");
            }
    for (int j = 0; j < GLOBALS; j++)
        for (int b = 0; b < 256; b++) {
            patch_v3_defaults(&p);
            p.g[j] = (int8_t)b;
            check(patch_v3_valid(&p) == oracle_patch_valid(&p), "g[j] exhaustive domain matches oracle");
        }
    for (int r = 0; r < MSRC_ROWS; r++)
        for (int i = 0; i < 4; i++)
            for (int b = 0; b < 256; b++) {
                patch_v3_defaults(&p);
                p.msrc[r][i] = (int8_t)b;
                int sv = (int)(int8_t)b;
                check(patch_v3_valid(&p) == ctrl_src(sv), "msrc exhaustive byte domain");

                patch_v3_defaults(&p);
                p.mdepth[r][i] = (int8_t)b;
                check(patch_v3_valid(&p) == (sv >= -mdepth_lim(r) && sv <= mdepth_lim(r)),
                      "mdepth exhaustive byte domain");
            }
    /* src == NONE with non-zero in-range mdepth is valid (v2 CUT*_DEPTH convention). */
    patch_v3_defaults(&p);
    p.msrc[0][0] = NONE;
    p.mdepth[0][0] = 12;
    check(patch_v3_valid(&p), "msrc NONE with in-range mdepth accepted");

    for (int k = 0; k < FX_PARAMS; k++)
        for (int b = 0; b < 256; b++) {
            patch_v3_defaults(&p);
            p.fx[k] = (int8_t)b;
            int sv = (int)(int8_t)b;
            check(patch_v3_valid(&p) == (sv >= 0 && sv <= 100), "fx exhaustive byte domain");
        }
    for (int pos = 0; pos < 8; pos++)
        for (int b = 0; b < 256; b++) {
            patch_v3_defaults(&p);
            p.name[pos] = (char)b;
            check(patch_v3_valid(&p) == (b >= 0x20 && b <= 0x7E), "name exhaustive byte domain");
        }

    /* BankV3 extcc domain via bank_v3_ram_valid. */
    BankV3 b;
    memset(&b, 0, sizeof b);
    /* Build a valid RAM bank first via load on empty NOR. */
    memset(nor, 0xFF, sizeof nor);
    reset_flash_counters();
    bank_v3_load_io(&b, &IO_REAL);
    for (int i = 0; i < 4; i++)
        for (int v = 0; v < 256; v++) {
            uint8_t old = b.extcc[i];
            b.extcc[i] = (uint8_t)v;
            check(bank_v3_ram_valid(&b) == (v <= 119), "bank_v3_ram_valid extcc exhaustive 0..255");
            b.extcc[i] = old;
        }
    for (int s = 0; s < 2; s++) {
        b.active_set = (uint8_t)s;
        check(bank_v3_ram_valid(&b) == (s == 0), "active_set 0 valid with group h.set 0, 1 invalid");
    }
    b.active_set = 0;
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

static void test_migration_and_render(void)
{
    Bank v2;
    bank_defaults(&v2);
    for (int k = 0; k < 4; k++) {
        PatchV3 pv;
        pattern_patch(&pv, 900u + (uint32_t)k * 17u);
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

    BankV3 b;
    int nowrite = 0;
    int kind = bank_v3_load_io(&b, &IO_REAL);
    check(kind == 1 && flash_ops == 0 && memcmp(nor, nor_snap, sizeof nor) == 0,
          "v2 migration in RAM performs ZERO flash writes (1 MiB byte-identical)");
    (void)nowrite;
    check(b.migrated == 1 && b.dirty == 0 && b.degraded == 0 && b.group_dirty == 0xFFu,
          "v2 migrated=1, dirty=0 (SAVE still writes), group_dirty all");
    check(bank_v3_ram_valid(&b), "migrated v2 BankV3 RAM valid");
    check(memcmp(b.extcc, v2.extcc, 4) == 0, "v2 extcc preserved in migration");
    static const char *const fnames[4] = {"GLASS   ", "FLINT   ", "MIST    ", "SINE    "};
    for (int k = 0; k < 4; k++) {
        PatchV3 *p3 = &b.group[0].p[k];
        check(memcmp(&p3->v[0][0], &v2.slot[k].v[0][0], 76) == 0 && memcmp(p3->g, v2.slot[k].g, 21) == 0,
              "v2 97-byte payload preserved byte-exact");
        check(memcmp(p3->name, fnames[k], 8) == 0, "migrated slot name preserved (001 GLASS etc.)");
        Patch as_patch;
        memcpy(&as_patch, p3, sizeof as_patch);
        check(hash_pcm_v2(&v2.slot[k], 1) == hash_pcm_v3(p3, 1),
              "migrated v3 renders bit-identical PCM to v2 (engine_init_v3/engine_set_v3)");
        /* Lots 13.1/13.2: both effects are wired (tests/chorus.c, tests/plate.c);
         * the preset name still never enters audio. */
        PatchV3 name_only = *p3;
        memcpy(name_only.name, "OTHER123", 8);
        check(hash_pcm_v3(p3, 0) == hash_pcm_v3(&name_only, 0),
              "lot 13.2: preset name leaves PCM bit-identical");
        PatchV3 chorus_only = *p3;
        chorus_only.fx[FX_CH_MIX] = 100;
        check(hash_pcm_v3(p3, 0) != hash_pcm_v3(&chorus_only, 0),
              "lot 13.1: Chorus Mix changes audio PCM");
        PatchV3 plate_only = *p3;
        plate_only.fx[FX_PL_MIX] = 80;
        check(hash_pcm_v3(p3, 0) != hash_pcm_v3(&plate_only, 0),
              "lot 13.2: Plate Mix changes audio PCM");
    }
    for (int s = 4; s < BANK_SLOTS; s++) {
        PatchV3 d;
        patch_v3_defaults(&d);
        check(memcmp(&b.group[s / 16].p[s % 16], &d, sizeof d) == 0, "migrated v2 slots 4..127 are INIT");
    }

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
    kind = bank_v3_load_io(&b, &IO_REAL);
    check(kind == 2 && flash_ops == 0 && memcmp(nor, nor_snap, sizeof nor) == 0 && b.migrated == 1 && b.dirty == 0,
          "v1 migrated in RAM without flash write, migrated=1 dirty=0");
    for (int k = 0; k < 4; k++)
        check(memcmp(&b.group[0].p[k].v[0][0], &v1_dec.slot[k].v[0][0], 97) == 0,
              "v1 slot migrated through shared bank_decode matches 97-byte prefix");
    const uint8_t defcc[4] = BANK_CC_DEFAULT;
    check(memcmp(b.extcc, defcc, 4) == 0, "v1 gets default CC map {1,2,11,64}");

    /* A/B seq selection: v1 in A (seq 1), v2 in B (seq 2) -> picks v2. */
    seed_obj(OBJ_BANK, &v2, sizeof v2);
    kind = bank_v3_load_io(&b, &IO_REAL);
    check(kind == 1 && memcmp(b.extcc, v2.extcc, 4) == 0, "A/B seq selection picks newer v2 copy");
}

/* ------------------------- 4. Corruption, wrong sizes, degradation ------------------------- */
static void test_corruption_and_sizes(void)
{
    BankV3 b, saved;
    int nowrite = 0;

    /* Wrong-size OBJ_BANK sweep with valid storage.c headers/CRCs. */
    static const uint32_t sizes[] = {1, 4, 51, 53, 200, 275, 277, 395, 397, 2208, 3840};
    uint8_t buf[3840];
    memset(buf, 0, sizeof buf);
    Bank bdef;
    bank_defaults(&bdef);
    memcpy(buf, &bdef, sizeof bdef);
    ManifestV3 m0;
    memset(&m0, 0, sizeof m0);
    m0.version = BANK_VERSION_V3; m0.bytes = sizeof m0; m0.active_set = 0; m0.gen = 9;
    m0.extcc[0] = 1; m0.extcc[1] = 2; m0.extcc[2] = 11; m0.extcc[3] = 64;
    for (int g = 0; g < BANK_GROUPS; g++)
        m0.group_gen[g] = (uint32_t)(g + 1);
    for (unsigned si = 0; si < sizeof(sizes) / sizeof(sizes[0]); si++) {
        uint32_t sz = sizes[si];
        if (sz <= sizeof(ManifestV3))
            memcpy(buf, &m0, sizeof m0);
        memset(nor, 0xFF, sizeof nor);
        reset_flash_counters();
        seed_obj(OBJ_BANK, buf, sz);
        memcpy(nor_snap, nor, sizeof nor);
        reset_flash_counters();
        check(bank_v3_load_io(&b, &IO_REAL) == 0 && flash_ops == 0 && memcmp(nor, nor_snap, sizeof nor) == 0 &&
              !b.dirty && !b.migrated && !b.degraded, "wrong-size OBJ_BANK rejected to clean defaults, 0 writes");
        check(b.group[0].p[0].name[0] == 'G' && b.group[0].p[3].name[0] == 'S' &&
              b.group[0].p[4].name[0] == 'I' && b.group[7].p[15].name[0] == 'I',
              "wrong-size fallback has factory 001-004 and INIT 005-128");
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
    check(bank_v3_load_io(&b, &IO_REAL) == 0 && flash_ops == 0 && memcmp(nor, nor_snap, sizeof nor) == 0,
          "oversized raw OBJ_BANK header (5000 B) rejected by st_size, 0 writes");

    /* Invalid ManifestV3 fields (52 B size) -> factory defaults return 0 (not native, not degraded). */
    for (int t = 0; t < 9; t++) {
        ManifestV3 bad = m0;
        if (t == 0) bad.version = 0x50525304u;
        if (t == 1) bad.bytes = 51;
        if (t == 2) bad.active_set = 2;
        if (t == 3) bad.gen = 0;
        if (t == 4) bad.gen = 0xFFFFFFFFu;
        if (t == 5) bad.extcc[2] = 120;
        if (t == 6) bad.group_gen[0] = 0;
        if (t == 7) bad.group_gen[3] = bad.gen;
        if (t == 8) bad.group_gen[7] = bad.gen + 5;
        memset(nor, 0xFF, sizeof nor);
        reset_flash_counters();
        seed_obj(OBJ_BANK, &bad, sizeof bad);
        memcpy(nor_snap, nor, sizeof nor);
        reset_flash_counters();
        check(bank_v3_load_io(&b, &IO_REAL) == 0 && flash_ops == 0 && memcmp(nor, nor_snap, sizeof nor) == 0 &&
              !b.degraded && b.group[0].p[0].name[0] == 'G',
              "domain-invalid ManifestV3 rejected to factory defaults, 0 writes");
    }

    /* Build a clean committed native v3 bank with custom CCs and patterned presets. */
    memset(nor, 0xFF, sizeof nor);
    reset_flash_counters();
    bank_v3_load_io(&saved, &IO_REAL);
    for (uint32_t g = 0; g < BANK_GROUPS; g++)
        for (int k = 0; k < GROUP_SLOTS; k++)
            pattern_patch(&saved.group[g].p[k], 31000u + g * 211u + (uint32_t)k * 7u);
    saved.extcc[0] = 9; saved.extcc[1] = 33; saved.extcc[2] = 100; saved.extcc[3] = 119;
    saved.dirty = 1; saved.group_dirty = 0xFFu;
    check(bank_v3_save_io(&saved, &IO_REAL) == 1, "native v3 seed SAVE ok");
    uint8_t nor_v3[0x100000];
    memcpy(nor_v3, nor, sizeof nor);

    check(bank_v3_load_io(&b, &IO_REAL) == 3 && !b.degraded && user_bank_equal(&b, &saved) &&
          b.active_set == saved.active_set, "native v3 baseline loads exact S0");

    /* A. Per-group corruptions: CRC-corrupted flash bytes, forged headers, domain fields,
     *    wrong size, erased pair, stale group_gen -> only that group becomes INIT in RAM. */
    uint32_t aset = saved.active_set;
    for (uint32_t g = 0; g < BANK_GROUPS; g++) {
        uint32_t obj = bank_v3_group_object(aset, g);
        for (int mode = 0; mode < 12; mode++) {
            memcpy(nor, nor_v3, sizeof nor);
            reset_flash_counters();
            uint32_t base = map_prod[obj];
            if (mode == 0) {
                /* Both copies payload bit-flip -> BSP payload CRC rejects st_load. */
                nor[base + 256 + 40] ^= 0x40;
                nor[base + 0x1000u + 256 + 40] ^= 0x40;
            } else {
                GroupObj f;
                check(st_load(obj, &f, sizeof f) == (int)sizeof f, "load active group for forging");
                if (mode == 1) f.h.magic ^= 1u;
                if (mode == 2) f.h.version = 2;
                if (mode == 3) f.h.group = (uint16_t)((g + 1u) % BANK_GROUPS);
                if (mode == 4) f.h.set = 1u - aset;
                if (mode == 5) f.h.gen = 0x77777777u; /* valid tag, != manifest group_gen[g] */
                if (mode == 10) f.h.gen = 0; /* sentinel gen 0 */
                if (mode == 11) f.p[0].g[CUT2_SRC] = O1; /* cutoff source must be control-only */
                if (mode == 6) f.p[3].msrc[1][2] = O1; /* operator source not allowed */
                if (mode == 7) f.p[15].mdepth[0][0] = 25; /* > 24 ST */
                if (mode == 8) { f.p[0].fx[7] = 101; f.p[1].name[4] = (char)0x01; }
                if (mode == 9)
                    seed_obj(obj, &f, sizeof f - 1u); /* wrong size (2207 B) with valid storage CRC */
                else
                    seed_obj(obj, &f, sizeof f); /* valid BSP CRC, rejected by app header/domain */
            }
            memcpy(nor_snap, nor, sizeof nor);
            reset_flash_counters();
            int kind = bank_v3_load_io(&b, &IO_REAL);
            int ok_basic = (kind == 3 && flash_ops == 0 && memcmp(nor, nor_snap, sizeof nor) == 0 &&
                            b.degraded == 1 && b.dirty == 1 && !b.migrated &&
                            bank_v3_ram_valid(&b) && (b.group_dirty & (1u << g)));
            check(ok_basic, "bad active group degrades cleanly with 0 flash writes");
            PatchV3 init_p;
            patch_v3_defaults(&init_p);
            int init_ok = 1, others_ok = 1;
            for (int k = 0; k < GROUP_SLOTS; k++)
                if (memcmp(&b.group[g].p[k], &init_p, sizeof init_p) != 0)
                    init_ok = 0;
            for (uint32_t g2 = 0; g2 < BANK_GROUPS; g2++)
                if (g2 != g && memcmp(b.group[g2].p, saved.group[g2].p, sizeof saved.group[g2].p) != 0)
                    others_ok = 0;
            check(init_ok && others_ok && memcmp(b.extcc, saved.extcc, 4) == 0,
                  "only degraded group becomes INIT; other 7 groups and extcc intact");

            /* Explicit SAVE repairs flash and next boot is clean native v3. */
            check(bank_v3_save_io(&b, &IO_REAL) == 1 && !b.degraded && !b.dirty,
                  "SAVE after group degradation repairs and clears flags");
            BankV3 rb;
            check(boot_load(&rb, &nowrite) == 3 && nowrite && !rb.degraded && user_bank_equal(&rb, &b),
                  "reboot after repair SAVE restores repaired bank byte-exact");
        }
    }

    /* Erased active-set group pair on flash (both A and B 0xFF) -> INIT for that group only. */
    for (uint32_t g = 0; g < BANK_GROUPS; g += 3) {
        memcpy(nor, nor_v3, sizeof nor);
        reset_flash_counters();
        uint32_t base = map_prod[bank_v3_group_object(aset, g)];
        memset(nor + base, 0xFF, 0x2000u);
        PatchV3 init_p;
        patch_v3_defaults(&init_p);
        check(bank_v3_load_io(&b, &IO_REAL) == 3 && b.degraded == 1 && b.dirty == 1 && flash_ops == 0,
              "erased group pair degrades group to INIT without write");
        check(memcmp(&b.group[g].p[0], &init_p, sizeof init_p) == 0, "erased group replaced by INIT defaults");
        for (uint32_t g2 = 0; g2 < BANK_GROUPS; g2++)
            if (g2 != g)
                check(memcmp(b.group[g2].p, saved.group[g2].p, sizeof saved.group[g2].p) == 0,
                      "every other group byte-identical after single group erase");
        check(memcmp(b.extcc, saved.extcc, 4) == 0, "CCs preserved after group erase");
    }

    /* All 8 active groups lost: still native manifest -> all INIT, extcc preserved, dirty, 0 writes. */
    memcpy(nor, nor_v3, sizeof nor);
    reset_flash_counters();
    for (uint32_t g = 0; g < BANK_GROUPS; g++)
        memset(nor + map_prod[bank_v3_group_object(aset, g)], 0xFF, 0x2000u);
    check(bank_v3_load_io(&b, &IO_REAL) == 3 && b.degraded == 1 && b.dirty == 1 && b.group_dirty == 0xFFu &&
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

    BankV3 b;
    int nowrite = 0;
    check(boot_load(&b, &nowrite) == 2 && nowrite && b.migrated == 1 && !b.dirty, "v1 boot migration clean");
    check(b.group[0].p[3].v[INDEX][0] == -42, "migrated v1 slot 3 value in RAM");
    check(bank_v3_save_io(&b, &IO_REAL) == 1, "explicit SAVE after migration returns 1");
    reset_flash_counters();
    check(bank_v3_save_io(&b, &IO_REAL) == 0 && flash_ops == 0, "clean SAVE = 0 return, 0 flash ops");

    memcpy(nor, nor_base, sizeof nor);
    reset_flash_counters();
    check(boot_load(&b, &nowrite) == 2 && nowrite, "fresh v1 boot for wear measurement");
    memcpy(nor_snap, nor, sizeof nor);
    reset_flash_counters();
    long er0 = erase_ops, pr0 = prog_ops, op0 = flash_ops;
    check(bank_v3_save_io(&b, &IO_REAL) == 1, "explicit migration SAVE returns 1");
    long d_er = erase_ops - er0, d_pr = prog_ops - pr0, d_ops = flash_ops - op0;
    printf("migration SAVE wear: erases=%ld programs=%ld total=%ld\n", d_er, d_pr, d_ops);
    check(d_er == 9 && d_pr == 82 && d_ops == 91, "first migration SAVE = 9 erases + 82 programs = 91 ops");
    check(b.active_set == 1, "first migration SAVE committed into set 1");
    check(memcmp(nor + 0xFC000u, nor_snap + 0xFC000u, 0x1000u) == 0,
          "legacy v1 copy A at 0xFC000 byte-identical after first v3 SAVE");
    check(memcmp(nor + 0xFD000u, nor_snap + 0xFD000u, 0x1000u) != 0,
          "manifest written to OBJ_BANK copy B (0xFD000)");
    check(memcmp(nor + 0x97000u, nor_snap + 0x97000u, 0x10000u) == 0,
          "set 0 group pairs (0x97000..0xA6FFF) untouched on first migration SAVE");
    for (int g = 0; g < 8; g++)
        check(memcmp(nor + 0xA7000u + 0x2000u * g, nor_snap + 0xA7000u + 0x2000u * g, 0x1000u) != 0,
              "set 1 group copy A sector changed");
    check(non_group_sectors_untouched(nor_snap, nor), "calibration, BLE, key_mac and all non-store sectors untouched");

    BankV3 back;
    check(boot_load(&back, &nowrite) == 3 && nowrite && !back.degraded && user_bank_equal(&back, &b),
          "reboot after migration SAVE restores all 128 presets and CCs, 0 writes");

    /* Edit slots across different groups INCLUDING slot 127 (index 127, preset 128). */
    b.group[0].p[0].v[MIX][0] = 66;
    bank_v3_touch_group(&b, 0);
    b.group[7].p[15].v[INDEX][2] = -77; /* preset 128 */
    b.group[7].p[15].name[0] = 'Z';
    bank_v3_touch_group(&b, 7);
    b.group[3].p[5].fx[3] = 55;
    bank_v3_touch_group(&b, 3);
    check(bank_v3_save_io(&b, &IO_REAL) == 1, "SAVE #2 populates set 0");
    BankV3 rb2;
    check(boot_load(&rb2, &nowrite) == 3 && nowrite && user_bank_equal(&rb2, &b) &&
          rb2.group[7].p[15].v[INDEX][2] == -77 && rb2.group[7].p[15].name[0] == 'Z',
          "reboot after SAVE #2 restores slot 128 edit and all presets");

    /* In-session warm cache `b`: SAVE #1 wrote set 1 (tags 1..8), SAVE #2 wrote set 0 with groups {0,3,7} edited.
     * So set 0 is synced with RAM tags, and set 1 lags on groups {0, 3, 7}. */
    b.group[4].p[1].v[MIX][0] = 13;
    bank_v3_touch_group(&b, 4); /* dirty group {4}; target of SAVE #3 is set 1 -> {4} dirty + {0,3,7} lagging = 4 groups */
    memcpy(nor_snap, nor, sizeof nor);
    reset_flash_counters();
    n_saved_objs = 0;
    check(bank_v3_save_io(&b, &IO_LOG) == 1, "SAVE #3 to set 1 returns 1");
    {
        /* group IDs for set 1 (IDs 11..18): written in ascending g order -> g=0(obj 11), g=3(obj 14), g=4(obj 15), g=7(obj 18), manifest 0 */
        const uint32_t exp3[] = {11u, 14u, 15u, 18u, 0u};
        expect_saved_objs(exp3, 5, "SAVE #3 writes lagging+dirty groups in order then manifest LAST");
    }
    check(flash_ops == 47 && erase_ops == 5 && prog_ops == 42,
          "4 groups + manifest = 5 erases + 42 programs = 47 ops");

    /* Next target is set 0: set 0 lags only group 4 (written to set 1 by SAVE #3). Edit group 5 too:
     * dirty {5} + lagging {4} -> writes g=4 (obj 4) then g=5 (obj 5) then manifest (obj 0). */
    b.group[5].p[15].v[PM_MOD][0] = 44;
    b.group[5].p[15].v[PM_MOD_SRC][0] = KEY; /* keep valid v2 pairing */
    bank_v3_touch_group(&b, 5);
    uint32_t t4 = 1u - b.active_set; /* SAVE #4 target set */
    uint32_t exp4[] = {bank_v3_group_object(t4, 4), bank_v3_group_object(t4, 5), 0u};
    n_saved_objs = 0;
    check(bank_v3_save_io(&b, &IO_LOG) == 1, "SAVE #4 sync of group 4 + dirty group 5 returns 1");
    expect_saved_objs(exp4, 3, "SAVE #4 writes group 4 then group 5 then manifest LAST");
    /* Now target next is set 1: set 1 lags only group 5. A CC-only edit still syncs lagging group 5! */
    b.extcc[1] = 77;
    bank_v3_touch_cc(&b);
    uint32_t grp5_target_obj = bank_v3_group_object(1u - b.active_set, 5);
    n_saved_objs = 0;
    check(bank_v3_save_io(&b, &IO_LOG) == 1, "CC edit with one lagging group still syncs that group first");
    {
        const uint32_t exp5_ok[] = {grp5_target_obj, 0u};
        expect_saved_objs(exp5_ok, 2, "CC edit syncs lagging group 5 of target set then manifest");
    }
    /* NOW both sets are fully synced with RAM tags on flash and in b.flash_gen: test pure 1-dirty-group SAVE. */
    b.group[6].p[0].v[MIX][0] = 51;
    bank_v3_touch_group(&b, 6); /* target is 1 - b.active_set */
    uint32_t target_grp_obj = bank_v3_group_object(1u - b.active_set, 6);
    memcpy(nor_snap, nor, sizeof nor);
    n_saved_objs = 0;
    er0 = erase_ops; pr0 = prog_ops; op0 = flash_ops;
    check(bank_v3_save_io(&b, &IO_LOG) == 1, "1 dirty group SAVE returns 1");
    {
        const uint32_t exp1g[] = {target_grp_obj, 0u};
        expect_saved_objs(exp1g, 2, "1 dirty group SAVE writes exactly 1 group object then OBJ_BANK");
    }
    check(erase_ops - er0 == 2 && prog_ops - pr0 == 12 && flash_ops - op0 == 14,
          "1 dirty group SAVE = 2 erases + 12 programs = 14 ops");
    uint32_t changed = 0;
    for (uint32_t s = 0; s < 0x100000u; s += 0x1000u)
        if (memcmp(nor + s, nor_snap + s, 0x1000u) != 0) {
            changed++;
            check(s == map_prod[target_grp_obj] || s == map_prod[target_grp_obj] + 0x1000u ||
                  s == map_prod[OBJ_BANK] || s == map_prod[OBJ_BANK] + 0x1000u,
                  "1 dirty group SAVE touched only group 6 target pair and OBJ_BANK pair");
        }
    check(changed == 2, "1 dirty group SAVE changed exactly 2 sectors");

    /* Pure CC-only SAVE once both sets are synced: after 1 dirty group SAVE to set 0, set 1 lags group 6.
     * A first CC pass syncs group 6 into set 1; once BOTH sets are synced, the next CC edit writes only manifest. */
    b.extcc[1] = 78;
    bank_v3_touch_cc(&b);
    check(bank_v3_save_io(&b, &IO_REAL) == 1, "CC sync pass brings set 1 group 6 tag level");
    b.extcc[1] = 79;
    bank_v3_touch_cc(&b);
    memcpy(nor_snap, nor, sizeof nor);
    reset_flash_counters();
    n_saved_objs = 0;
    er0 = erase_ops; pr0 = prog_ops; op0 = flash_ops;
    check(bank_v3_save_io(&b, &IO_LOG) == 1, "CC-only SAVE returns 1");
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
    check(boot_load(&back, &nowrite) == 3 && nowrite && back.extcc[1] == 79 && user_bank_equal(&back, &b),
          "reboot after CC-only SAVE preserves all 128 presets and new CC");

    /* Wraparound / gen_alloc exhaustion reseed paths. */
    b.gen_alloc = 0xFFFFFFFEu;
    bank_v3_touch_group(&b, 6); /* bank3_alloc_tag reseeds inside touch */
    check(b.gen_alloc == 10u && b.group_gen[6] == 9u, "touch_group reseeds near 0xFFFFFFFE");
    check(bank_v3_save_io(&b, &IO_REAL) == 1 && boot_load(&back, &nowrite) == 3 && nowrite &&
          user_bank_equal(&back, &b), "SAVE/reload after touch reseed works");
    b.group[1].p[1].v[MIX][0] = 31;
    bank_v3_touch_group(&b, 1);
    b.gen_alloc = 0xFFFFFFFFu; /* simulate overflow before SAVE -> save reseed */
    check(bank_v3_save_io(&b, &IO_REAL) == 1 && boot_load(&back, &nowrite) == 3 && nowrite &&
          user_bank_equal(&back, &b) && back.group[1].p[1].v[MIX][0] == 31,
          "SAVE with gen_alloc overflow reseeds all group tags and persists");
}

/* ------------------------- 6. Exhaustive partial SAVE sweeps ------------------------- */
static uint8_t nor_s1[0x100000];
static uint8_t nor_s0_buf[0x100000];
static BankV3 sw_s1, sw_boot, sw_re, sw_tmp, s0_boot, edit_bank, sess_bank;

typedef struct { long cut_cases, fail_cases, recoveries; } SweepStats;

static void run_sweep(const char *name, const uint8_t *nor_s0, const BankV3 *b_s0_boot,
                      int s0_kind, const BankV3 *b_edit, long expected_clean_ops, SweepStats *st)
{
    memcpy(nor, nor_s0, sizeof nor);
    reset_flash_counters();
    sw_tmp = *b_edit;
    check(bank_v3_save_io(&sw_tmp, &IO_REAL) == 1, "sweep reference clean SAVE returns 1");
    long total_ops = flash_ops;
    check(expected_clean_ops < 0 || total_ops == expected_clean_ops, "sweep clean op count matches expectation");
    memcpy(nor_s1, nor, sizeof nor);
    int nowrite = 0;
    check(boot_load(&sw_s1, &nowrite) == 3 && nowrite && !sw_s1.degraded &&
          bank_v3_ram_valid(&sw_s1) && user_bank_equal(&sw_s1, b_edit),
          "clean reference S1 loads identically after reboot");
    check(!user_bank_equal(&sw_s1, b_s0_boot), "S0 and S1 user data differ in sweep");

    long cut_s0 = 0, cut_s1 = 0;
    for (long cut = 1; cut <= total_ops + 1; cut++) {
        memcpy(nor, nor_s0, sizeof nor);
        reset_flash_counters();
        cut_at = cut;
        sw_tmp = *b_edit;
        int rc = bank_v3_save_io(&sw_tmp, &IO_REAL);
        int did_cut = cut_reached;
        cut_at = 0; cut_reached = 0;
        if (cut <= total_ops) {
            check(did_cut && rc < 0, "power cut at op <= total_ops makes SAVE report failure");
            check(user_bank_equal(&sw_tmp, b_edit) && (sw_tmp.dirty || sw_tmp.migrated) &&
                  bank_v3_ram_valid(&sw_tmp), "cut SAVE keeps RAM edits and dirty/migrated flag");
        }
        check(non_group_sectors_untouched(nor_s0, nor), "power cut never touches non-group/BANK/CAL/BLE sectors");

        int kind = boot_load(&sw_boot, &nowrite);
        check(nowrite && bank_v3_ram_valid(&sw_boot) && !sw_boot.degraded,
              "boot after power cut never writes flash, never partially degrades bank");
        if (cut <= total_ops) {
            if (user_bank_equal(&sw_boot, b_s0_boot)) cut_s0++;
            check(user_bank_equal(&sw_boot, b_s0_boot) && kind == s0_kind,
                  "boot after cut before manifest commit loads S0 exactly (no S0/S1 mix)");
        } else {
            if (user_bank_equal(&sw_boot, &sw_s1)) cut_s1++;
            check(user_bank_equal(&sw_boot, &sw_s1) && kind == 3,
                  "boot past manifest commit loads S1 exactly");
        }
        apply_target_edit(&sw_boot, b_edit);
        int rrc = bank_v3_save_io(&sw_boot, &IO_REAL);
        check(rrc == (cut <= total_ops ? 1 : 0),
              cut <= total_ops ? "SAVE after power-cut recovery succeeds" : "uncut run already committed S1: clean SAVE returns 0");
        check(boot_load(&sw_re, &nowrite) == 3 && nowrite && !sw_re.degraded &&
              user_bank_equal(&sw_re, b_edit), "reboot after recovery SAVE holds full S1");
        st->recoveries++;
    }
    check(cut_s0 == total_ops && cut_s1 == 1, "cut sweep: every cut loads S0, uncut run loads S1");

    for (long fail = 1; fail <= total_ops; fail++) {
        memcpy(nor, nor_s0, sizeof nor);
        reset_flash_counters();
        fail_at = fail;
        sw_tmp = *b_edit;
        int rc = bank_v3_save_io(&sw_tmp, &IO_REAL);
        fail_at = 0;
        check(rc < 0, "injected flash I/O failure makes SAVE return error");
        check(flash_ops == fail, "SAVE aborts immediately on failed flash op (no extra flash ops)");
        check(user_bank_equal(&sw_tmp, b_edit) && (sw_tmp.dirty || sw_tmp.migrated) &&
              bank_v3_ram_valid(&sw_tmp), "failed SAVE preserves RAM edits and dirty flag");
        check(non_group_sectors_untouched(nor_s0, nor), "failed SAVE leaves non-group/BANK/CAL/BLE sectors untouched");

        check(boot_load(&sw_boot, &nowrite) == s0_kind && nowrite && !sw_boot.degraded &&
              bank_v3_ram_valid(&sw_boot) && user_bank_equal(&sw_boot, b_s0_boot),
              "reboot after failed SAVE loads previous S0 exactly");

        check(bank_v3_save_io(&sw_tmp, &IO_REAL) == 1, "in-session SAVE retry after failure succeeds");
        check(boot_load(&sw_re, &nowrite) == 3 && nowrite && !sw_re.degraded &&
              user_bank_equal(&sw_re, b_edit), "reboot after in-session retry loads S1");

        apply_target_edit(&sw_boot, b_edit);
        check(bank_v3_save_io(&sw_boot, &IO_REAL) == 1, "SAVE after reboot from failed-SAVE flash succeeds");
        check(boot_load(&sw_re, &nowrite) == 3 && nowrite && !sw_re.degraded &&
              user_bank_equal(&sw_re, b_edit), "reboot after post-reboot retry loads S1");
        st->recoveries += 2;
        st->fail_cases++;
    }
    st->cut_cases += total_ops + 1;
    printf("sweep %-22s clean_ops=%ld cut_runs=%ld fail_runs=%ld ok (S0=%ld, S1=%ld)\n",
           name, total_ops, total_ops + 1, total_ops, cut_s0, cut_s1);
}

static void test_partial_save_sweeps(SweepStats *tot)
{
    /* S_A: legacy v1 in OBJ_BANK -> first v3 SAVE interrupted at every flash op. */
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
    bank_v3_touch_group(&edit_bank, 0);
    edit_bank.group[7].p[15].v[INDEX][1] = -50; /* slot 128 also edited during first migration SAVE */
    bank_v3_touch_group(&edit_bank, 7);
    run_sweep("legacy-v1-first-save", nor_s0_buf, &s0_boot, s0_kind, &edit_bank, 91, tot);

    /* S_B: legacy v2 in OBJ_BANK with custom CCs -> first v3 SAVE. */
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
    bank_v3_touch_group(&edit_bank, 0);
    bank_v3_touch_cc(&edit_bank);
    run_sweep("legacy-v2-first-save", nor_s0_buf, &s0_boot, s0_kind, &edit_bank, 91, tot);

    /* S_C: cold v3 S0 committed once, all 8 groups + CC changed. */
    memset(nor, 0xFF, sizeof nor);
    reset_flash_counters();
    bank_v3_load_io(&sess_bank, &IO_REAL);
    for (uint32_t g = 0; g < BANK_GROUPS; g++)
        for (int k = 0; k < GROUP_SLOTS; k++)
            pattern_patch(&sess_bank.group[g].p[k], 1000u + g * 501u + (uint32_t)k * 13u);
    sess_bank.extcc[0] = 7; sess_bank.extcc[3] = 118;
    sess_bank.dirty = 1; sess_bank.group_dirty = 0xFFu;
    check(bank_v3_save_io(&sess_bank, &IO_REAL) == 1, "S_C setup first v3 save");
    memcpy(nor_s0_buf, nor, sizeof nor);
    s0_kind = boot_load(&s0_boot, NULL);
    edit_bank = s0_boot;
    for (uint32_t g = 0; g < BANK_GROUPS; g++)
        for (int k = 0; k < GROUP_SLOTS; k++)
            pattern_patch(&edit_bank.group[g].p[k], 50000u + g * 733u + (uint32_t)k * 29u);
    edit_bank.extcc[1] = 91;
    for (uint32_t g = 0; g < BANK_GROUPS; g++)
        bank_v3_touch_group(&edit_bank, g);
    bank_v3_touch_cc(&edit_bank);
    run_sweep("cold-v3-all-groups", nor_s0_buf, &s0_boot, s0_kind, &edit_bank, 91, tot);

    /* S_D: warm session, target set 1 has group 2 lagging; dirty 2 more groups -> {0,2,7} = 3 groups + manifest = 36 ops. */
    memset(nor, 0xFF, sizeof nor);
    reset_flash_counters();
    bank_v3_load_io(&sess_bank, &IO_REAL);
    sess_bank.dirty = 1; sess_bank.group_dirty = 0xFFu;
    check(bank_v3_save_io(&sess_bank, &IO_REAL) == 1, "warm setup SAVE 1 (set 1)");
    pattern_patch(&sess_bank.group[2].p[1], 99999u);
    bank_v3_touch_group(&sess_bank, 2);
    check(bank_v3_save_io(&sess_bank, &IO_REAL) == 1, "warm setup SAVE 2 (set 0, leaves group 2 lagging on set 1)");
    edit_bank = sess_bank;
    pattern_patch(&edit_bank.group[0].p[0], 70001u); bank_v3_touch_group(&edit_bank, 0);
    pattern_patch(&edit_bank.group[7].p[15], 90001u); bank_v3_touch_group(&edit_bank, 7); /* slot 128 */
    memcpy(nor_s0_buf, nor, sizeof nor);
    s0_kind = boot_load(&s0_boot, NULL);
    run_sweep("warm-dirty-lagging", nor_s0_buf, &s0_boot, s0_kind, &edit_bank, 36, tot);

    /* S_E: warm session with BOTH sets fully synced -> edit group 6 only -> 1 group + manifest = 14 ops. */
    memset(nor, 0xFF, sizeof nor);
    reset_flash_counters();
    bank_v3_load_io(&sess_bank, &IO_REAL);
    sess_bank.dirty = 1; sess_bank.group_dirty = 0xFFu;
    check(bank_v3_save_io(&sess_bank, &IO_REAL) == 1, "sync setup SAVE A (set 1)");
    sess_bank.extcc[0] = 45;
    bank_v3_touch_cc(&sess_bank);
    check(bank_v3_save_io(&sess_bank, &IO_REAL) == 1, "sync setup SAVE B (set 0): both flash_gen caches synced");
    memcpy(nor_s0_buf, nor, sizeof nor);
    s0_kind = boot_load(&s0_boot, NULL);
    sess_bank.group[6].p[7].v[MIX][0] = 61;
    bank_v3_touch_group(&sess_bank, 6);
    run_sweep("warm-1-group", nor_s0_buf, &s0_boot, s0_kind, &sess_bank, 14, tot);

    /* S_F: continue session `sess_bank` until BOTH sets are fully synced again, then pure CC -> 3 ops. */
    memcpy(nor, nor_s0_buf, sizeof nor); /* flash back at committed S0 */
    sess_bank.dirty = 1; /* ensure SAVE runs for sync */
    check(bank_v3_save_io(&sess_bank, &IO_REAL) == 1, "sync pass to set 1 writes group 6");
    sess_bank.extcc[0] = 46;
    bank_v3_touch_cc(&sess_bank);
    check(bank_v3_save_io(&sess_bank, &IO_REAL) == 1, "sync pass to set 0 syncs lagging group 6 there");
    memcpy(nor_s0_buf, nor, sizeof nor);
    s0_kind = boot_load(&s0_boot, NULL);
    sess_bank.extcc[0] = 47;
    bank_v3_touch_cc(&sess_bank);
    run_sweep("warm-pure-cc", nor_s0_buf, &s0_boot, s0_kind, &sess_bank, 3, tot);
}

int main(void)
{
    SweepStats sw = {0, 0, 0};
    test_sizes_and_map();
    test_defaults_and_independence();
    test_domains_exhaustive();
    test_migration_and_render();
    test_corruption_and_sizes();
    test_save_layout_and_wear();
    test_partial_save_sweeps(&sw);
    printf("bank3 totals: checks=%ld failures=%ld power_cut_cases=%ld write_error_cases=%ld recoveries=%ld\n",
           checks, failures, sw.cut_cases, sw.fail_cases, sw.recoveries);
    if (failures) {
        printf("BANK3 PRODUCTION FAIL\n");
        return 1;
    }
    printf("BANK3 PRODUCTION PASS\n");
    return 0;
}
