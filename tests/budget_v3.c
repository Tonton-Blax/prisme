/* PRISME 03 lot 10 — host budget/model/store-protocol verification against the
 * unmodified fm1-base device/storage.c (A/B sectors, CRC-32, commit header last,
 * readback verification) on a simulated 1 MiB SPI NOR with power-cut and I/O-error
 * injection. Build command (no Makefile change):
 *   cc -std=c99 -DPLAT_HOST -O2 -ffp-contract=off -Wall -Wextra -Werror \
 *      -Iprisme -I.upstream/fm1-base/include -I.upstream/fm1-base/device \
 *      tests/budget_v3.c -lm -o <tmp>/budget_v3
 * Optional UBSan: add -fsanitize=undefined.
 */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "engine.c" /* prisme/engine.c: pulls in prisme/app.h and plat.h */

/* Simulated NOR flash hooks for device/storage.c (defined before storage.c). */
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
            return 0; /* power off: nothing after the cut reaches the chip */
        if (opn == cut_at) {
            memset(nor + off, 0xFF, 2048u); /* half sector erased (fm1-soc spiflash.rs model) */
            cut_reached = 1;
            return 0;
        }
    }
    if (fail_at > 0 && opn == fail_at)
        return -9; /* flash I/O error returned to storage.c */
    memset(nor + off, 0xFF, 4096u);
    return 0;
}

static int st_prog(uint32_t off, const void *src, uint32_t n)
{
    if (n > 256u || (off & 0xFFu) + n > 256u || !store_range_ok(off, n))
        return -8; /* page wrap or outside FL_STORE_OK */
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

#include "budget_v3.h"

#undef APP_STORE_MAP
#define APP_STORE_MAP V3_STORE_MAP
#define OBJ_NOBJ V3_OBJ_NOBJ
#if defined(__clang__) || defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#endif
#include "storage.c" /* unmodified .upstream/fm1-base/device/storage.c */
#if defined(__clang__) || defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

static const V3StoreIO V3_IO = {st_load, st_size, st_load_head, st_save};

static long checks = 0;
static long failures = 0;
static void check_impl(int ok, const char *what, int line)
{
    checks++;
    if (!ok) {
        if (failures < 40)
            printf("FAIL: %s (line %d)\n", what, line);
        failures++;
    }
}
#define check(ok, what) check_impl((ok), (what), __LINE__)

static const uint32_t map19[V3_OBJ_NOBJ] = V3_STORE_MAP;

static int is_store_object_sector(uint32_t base)
{
    if (base == map19[V3_OBJ_BANK] || base == map19[V3_OBJ_BANK] + 0x1000u)
        return 1;
    for (uint32_t obj = V3_OBJ_GRP_BASE; obj < V3_OBJ_NOBJ; obj++)
        if (base == map19[obj] || base == map19[obj] + 0x1000u)
            return 1;
    return 0;
}

static int non_group_sectors_untouched(const uint8_t *before, const uint8_t *after)
{
    for (uint32_t s = 0; s < 0x100000u; s += 0x1000u)
        if (!is_store_object_sector(s) && memcmp(before + s, after + s, 0x1000u) != 0)
            return 0;
    return 1;
}

static void reset_flash_counters(void)
{
    flash_ops = erase_ops = prog_ops = 0;
    cut_at = fail_at = 0;
    cut_reached = 0;
}

/* Fresh boot: poison BSP's static st_buf to prove nothing leaks from previous run's RAM. */
static int boot_load(V3Bank *b, int *no_write_ok)
{
    memcpy(nor_snap, nor, sizeof nor);
    memset(st_buf, 0xA5, sizeof st_buf);
    long ops_before = flash_ops;
    int kind = v3_bank_load(b, &V3_IO);
    if (no_write_ok)
        *no_write_ok = (memcmp(nor, nor_snap, sizeof nor) == 0) && (flash_ops == ops_before);
    return kind;
}

static int user_bank_equal(const V3Bank *a, const V3Bank *b)
{
    if (memcmp(a->extcc, b->extcc, 4) != 0)
        return 0;
    for (int g = 0; g < (int)V3_GROUPS; g++)
        if (memcmp(a->group[g].p, b->group[g].p, sizeof a->group[g].p) != 0)
            return 0;
    return 1;
}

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
    for (int r = 0; r < (int)V3_MOD_DESTS; r++) {
        int lim = v3_mdepth_limit(r);
        for (int i = 0; i < 4; i++) {
            uint32_t s = seed * 2654435761u + (uint32_t)(r * 977 + i * 131);
            p->msrc[r][i] = ctrl[(s >> 5) % 15u];
            p->mdepth[r][i] = (int8_t)((int)((s >> 11) % (uint32_t)(2 * lim + 1)) - lim);
        }
    }
    for (int k = 0; k < (int)V3_FX_PARAMS; k++)
        p->fx[k] = (int8_t)((seed * 17u + (uint32_t)k * 29u) % 101u);
    static const char abc[] = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";
    for (int i = 0; i < (int)V3_NAME_LEN; i++)
        p->name[i] = abc[(seed + (uint32_t)i * 11u) % (sizeof(abc) - 1u)];
    if (!v3_patch_valid(p)) {
        printf("internal error: pattern_patch invalid seed=%u\n", seed);
        abort();
    }
}

static void apply_user_edits(V3Bank *dst, const V3Bank *src)
{
    int same_extcc = memcmp(dst->extcc, src->extcc, 4) == 0;
    for (uint32_t g = 0; g < V3_GROUPS; g++) {
        int changed = memcmp(dst->group[g].p, src->group[g].p, sizeof dst->group[g].p) != 0 ||
                      ((src->group_dirty >> g) & 1u);
        memcpy(dst->group[g].p, src->group[g].p, sizeof dst->group[g].p);
        if (changed)
            v3_bank_touch_group(dst, g);
    }
    memcpy(dst->extcc, src->extcc, 4);
    if (!same_extcc)
        v3_bank_touch_cc(dst);
    dst->dirty = 1;
}

/* ------------------------- 1. Sizes and flash map ------------------------- */
static void test_sizes_and_map(void)
{
    uint32_t map[V3_OBJ_NOBJ];
    memcpy(map, map19, sizeof map);
    check(v3_store_map_valid(map), "V3_STORE_MAP passes non-overlap/region/historical check");
    check(map[V3_OBJ_BANK] == 0xFC000u && map[V3_OBJ_PANEL] == 0xDC000u && map[V3_OBJ_BLE] == 0xDE000u,
          "historical object offsets unchanged");
    check(v3_obj_for(0, 0) == 3 && v3_obj_for(0, 7) == 10 && v3_obj_for(1, 0) == 11 && v3_obj_for(1, 7) == 18,
          "group object IDs 3..18");

    static const struct { uint32_t idx, val; } bad[] = {
        {3, 0xDB000u},  /* overlaps OBJ_PANEL at 0xDC000 (build.store_errors misses this!) */
        {4, 0x98000u},  /* overlaps previous group pair */
        {3, 0x97001u},  /* not 4 KiB aligned */
        {18, 0xDB000u}, /* pair runs into OBJ_PANEL */
        {3, 0xE0000u},  /* OTA loader staging */
        {3, 0xE2000u},  /* crashlog sectors */
        {3, 0xE5000u},  /* AUTO pair: outside PRISME's packed proposal */
        {0, 0xFB000u},  /* moves OBJ_BANK */
        {1, 0xDA000u},  /* moves OBJ_PANEL */
        {2, 0xDD000u},  /* moves OBJ_BLE onto OBJ_PANEL B */
        {3, 0x95000u},  /* XDATA0 below PLAT_DATA_LO */
        {18, 0x93000u}, /* XDATA0 */
    };
    for (unsigned i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        memcpy(map, map19, sizeof map);
        map[bad[i].idx] = bad[i].val;
        char msg[96];
        snprintf(msg, sizeof msg, "bad map case %u rejected by v3_store_map_valid", i);
        check(!v3_store_map_valid(map), msg);
    }

    printf("sizes: PatchV3=%zu GroupHdr=%zu GroupObj=%zu ManifestV3=%zu SnapshotV3=%zu V3Bank=%zu "
           "(v2 Patch=%zu Bank=%zu BankV1=%zu, st_buf=%zu, PLAT_STORE_MAX=%u)\n",
           sizeof(PatchV3), sizeof(GroupHdr), sizeof(GroupObj), sizeof(ManifestV3), sizeof(SnapshotV3),
           sizeof(V3Bank), sizeof(Patch), sizeof(Bank), sizeof(BankV1), sizeof(st_buf), PLAT_STORE_MAX);
}

/* ------------------------- 2. Exhaustive domains -------------------------- */
static void test_domains_exhaustive(void)
{
    PatchV3 p;
    v3_init_patch(&p);
    check(v3_patch_valid(&p), "INIT patch valid");

    for (int r = 0; r < (int)V3_MOD_DESTS; r++) {
        int lim = v3_mdepth_limit(r);
        for (int i = 0; i < 4; i++) {
            for (int b = 0; b < 256; b++) {
                v3_init_patch(&p);
                p.msrc[r][i] = (int8_t)b;
                int sv = (int)(int8_t)b;
                check(v3_patch_valid(&p) == v3_control_source(sv), "msrc exhaustive byte domain");
            }
            for (int b = 0; b < 256; b++) {
                v3_init_patch(&p);
                p.mdepth[r][i] = (int8_t)b;
                int sv = (int)(int8_t)b;
                check(v3_patch_valid(&p) == (sv >= -lim && sv <= lim), "mdepth exhaustive byte domain");
            }
        }
    }
    for (int k = 0; k < (int)V3_FX_PARAMS; k++) {
        for (int b = 0; b < 256; b++) {
            v3_init_patch(&p);
            p.fx[k] = (int8_t)b;
            int sv = (int)(int8_t)b;
            check(v3_patch_valid(&p) == (sv >= 0 && sv <= 100), "fx exhaustive byte domain");
        }
    }
    for (int pos = 0; pos < (int)V3_NAME_LEN; pos++) {
        for (int b = 0; b < 256; b++) {
            v3_init_patch(&p);
            p.name[pos] = (char)b;
            check(v3_patch_valid(&p) == (b >= 0x20 && b <= 0x7E), "name exhaustive byte domain");
        }
    }
    for (int s = 0; s < SOURCES + 2; s++) {
        v3_init_patch(&p);
        p.g[CUT1_SRC] = (int8_t)s;
        check(v3_patch_valid(&p) == (s == NONE || (s >= E1 && s <= X4)), "cutoff source control-only domain");
    }

    ManifestV3 m;
    memset(&m, 0, sizeof m);
    m.version = V3_BANK_VERSION_V3;
    m.bytes = sizeof m;
    m.active_set = 0;
    m.gen = 9;
    m.extcc[0] = 1; m.extcc[1] = 2; m.extcc[2] = 11; m.extcc[3] = 64;
    for (int g = 0; g < (int)V3_GROUPS; g++)
        m.group_gen[g] = (uint32_t)(g + 1);
    check(v3_manifest_valid(&m), "baseline manifest valid");
    for (int b = 0; b < 256; b++) {
        for (int i = 0; i < 4; i++) {
            ManifestV3 t = m;
            t.extcc[i] = (uint8_t)b;
            check(v3_manifest_valid(&t) == (b <= 119), "manifest extcc exhaustive 0..119");
        }
        ManifestV3 t = m;
        t.active_set = (uint32_t)b;
        check(v3_manifest_valid(&t) == (b <= 1), "manifest active_set domain");
    }
    m.bytes = 53;
    check(!v3_manifest_valid(&m), "manifest self-size mismatch rejected");
    m.bytes = sizeof m;
    m.group_gen[7] = 0;
    check(!v3_manifest_valid(&m), "manifest zero group_gen rejected");
    m.group_gen[7] = 0xFFFFFFFFu;
    check(!v3_manifest_valid(&m), "manifest 0xFFFFFFFF group_gen sentinel rejected");
    m.group_gen[7] = 1; m.gen = 9; m.group_gen[7] = 9;
    check(!v3_manifest_valid(&m), "manifest group_gen >= watermark rejected");
}

/* ------------------------- 3. Migration & render -------------------------- */
static uint64_t hash_pcm(const Patch *p)
{
    engine_init(p);
    int32_t lr[2 * 128];
    uint64_t h = 1469598103934665603ull;
    engine_note(0, 60, 100);
    engine_note(1, 64, 90);
    for (int b = 0; b < 120; b++) {
        if (b == 70)
            engine_note(0, 60, 0);
        engine_render(lr, 128, 4096);
        for (int i = 0; i < 2 * 128; i++) {
            h ^= (uint32_t)lr[i];
            h *= 1099511628211ull;
        }
    }
    engine_stop();
    return h;
}

static void seed_obj(uint32_t obj, const void *payload, uint32_t len)
{
    check(st_save(obj, payload, len) == 0, "fixture st_save ok");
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

    memset(nor, 0xFF, sizeof nor);
    reset_flash_counters();
    seed_obj(V3_OBJ_BANK, &v2, sizeof v2);
    V3Bank b;
    int nowrite = 0;
    int kind = boot_load(&b, &nowrite);
    check(kind == 1 && nowrite, "v2 migration in RAM writes nothing to flash");
    check(b.migrated == 1 && b.dirty == 0, "v2 migrated flag set, UI dirty clear until edit");
    check(v3_bank_ram_valid(&b), "migrated v2 V3Bank RAM valid");
    check(memcmp(b.extcc, v2.extcc, 4) == 0, "v2 extcc preserved in migration");
    for (int k = 0; k < 4; k++) {
        PatchV3 *p3 = &b.group[0].p[k];
        check(memcmp(&p3->v[0][0], &v2.slot[k].v[0][0], 76) == 0 && memcmp(p3->g, v2.slot[k].g, 21) == 0,
              "v2 97-byte payload preserved byte-exact");
        check(v3_patch_valid(p3) && p3->fx[V3_FX_CH_MIX] == 0 && p3->fx[V3_FX_PL_MIX] == 0,
              "migrated v3 additions neutral");
        Patch as_patch;
        memcpy(&as_patch, p3, sizeof as_patch);
        check(hash_pcm(&v2.slot[k]) == hash_pcm(&as_patch), "migrated v3 prefix renders bit-identical PCM to v2");
    }

    /* Legacy v1 in A (seq 1), then v2 in B (seq 2): storage.c picks higher seq B. */
    BankV1 v1;
    v1.version = V3_BANK_VERSION_V1;
    /* Build v1 within the exact 17 v1 domains. */
    static const int8_t lo17[17] = {-100, 0, 0, -100, 0, 0, 0, 0, 0, -99, 0, 0, 0, 0, 0, 0, 0};
    static const int8_t hi17[17] = {100, 12, 100, 100, 12, 4, 5, 100, 18, 99, 100, 100, 100, 100, 100, 3, 1};
    for (int k = 0; k < 4; k++)
        for (int j = 0; j < 17; j++)
            for (int i = 0; i < 4; i++) {
                unsigned span = (unsigned)(hi17[j] - lo17[j] + 1);
                v1.slot[k].v[j][i] = (int8_t)(lo17[j] + (int)((k * 71u + j * 37u + i * 13u + 5u) % span));
            }

    memset(nor, 0xFF, sizeof nor);
    reset_flash_counters();
    seed_obj(V3_OBJ_BANK, &v1, sizeof v1);
    seed_obj(V3_OBJ_BANK, &v2, sizeof v2);
    kind = boot_load(&b, &nowrite);
    check(kind == 1 && nowrite && b.group[0].p[0].v[INDEX][0] == v2.slot[0].v[INDEX][0],
          "A/B seq selection picks newer v2 copy B");

    memset(nor, 0xFF, sizeof nor);
    reset_flash_counters();
    seed_obj(V3_OBJ_BANK, &v1, sizeof v1);
    kind = boot_load(&b, &nowrite);
    check(kind == 2 && nowrite && b.migrated == 1, "v1 migrated in RAM without flash write");
    for (int k = 0; k < 4; k++) {
        check(memcmp(b.group[0].p[k].v, v1.slot[k].v, sizeof v1.slot[k].v) == 0, "v1 68-byte rows preserved");
        check(b.group[0].p[k].v[PM_MOD_SRC][0] == NONE && b.group[0].p[k].v[PM_MOD][0] == 0,
              "v1 PM Mod fields default neutral");
        check(b.group[0].p[k].g[FILTER_ON] == 0 && b.group[0].p[k].g[CUTOFF] == 100, "v1 filter defaults off");
    }
    const uint8_t defcc[4] = BANK_CC_DEFAULT;
    check(memcmp(b.extcc, defcc, 4) == 0, "v1 gets default CC map");

    Bank bad = v2;
    bad.slot[2].v[RATIO][0] = 19;
    memset(nor, 0xFF, sizeof nor);
    reset_flash_counters();
    seed_obj(V3_OBJ_BANK, &bad, sizeof bad);
    kind = boot_load(&b, &nowrite);
    check(kind == 0 && nowrite && b.dirty == 0 && b.migrated == 0 && v3_bank_ram_valid(&b),
          "domain-invalid v2 rejected to defaults with zero flash write");

    uint8_t over[sizeof(Bank) + 1];
    memcpy(over, &v2, sizeof v2);
    over[sizeof v2] = 0x5A;
    memset(nor, 0xFF, sizeof nor);
    reset_flash_counters();
    seed_obj(V3_OBJ_BANK, over, sizeof over);
    kind = boot_load(&b, &nowrite);
    check(kind == 0 && nowrite, "oversized OBJ_BANK (397 B) rejected before load, no write");

    /* Corrupt one v3 group on flash (both copies) -> group 4 alone degrades, no write. */
    memset(nor, 0xFF, sizeof nor);
    reset_flash_counters();
    V3Bank v3b;
    boot_load(&v3b, NULL);
    v3b.dirty = 1;
    v3b.group_dirty = 0xFFu;
    check(v3_bank_save(&v3b, &V3_IO) == 1, "initial v3 save ok");
    uint32_t bad_obj = v3_obj_for(v3b.active_set, 4);
    nor[map19[bad_obj] + 256 + 40] ^= 0x40;
    nor[map19[bad_obj] + 0x1000u + 256 + 40] ^= 0x40;
    kind = boot_load(&b, &nowrite);
    check(kind == 3 && nowrite && b.degraded == 1 && b.dirty == 1 && v3_bank_ram_valid(&b),
          "corrupt single v3 group degrades to INIT in RAM, no implicit write");
    check(b.group[4].p[0].name[0] == 'I' && b.group[0].p[0].name[0] != 'I',
          "degraded group 4 is INIT while group 0 keeps saved patch");
    check(v3_bank_save(&b, &V3_IO) == 1, "SAVE after degraded load succeeds");
    V3Bank b2;
    kind = boot_load(&b2, &nowrite);
    check(kind == 3 && nowrite && b2.degraded == 0 && user_bank_equal(&b, &b2),
          "SAVE after degraded load commits clean all-group state");

    /* Valid BSP CRC but wrong logical group tag inside GroupHdr: app header check catches it. */
    GroupObj forged;
    memset(&forged, 0, sizeof forged);
    uint32_t bad_obj2 = v3_obj_for(b.active_set, 4);
    v3_group_fill_init(&forged, b.active_set, 99, 77); /* wrong group index and gen */
    seed_obj(bad_obj2, &forged, sizeof forged);
    kind = boot_load(&b, &nowrite);
    check(kind == 3 && nowrite && b.degraded == 1 && v3_bank_ram_valid(&b),
          "forged GroupHdr (valid flash CRC, wrong group/gen) rejected without write");
}

/* ------------------------- 4. Flash layout & SAVE ------------------------- */
static void seed_system_sectors(void)
{
    memset(nor, 0xFF, sizeof nor);
    uint8_t cal[32];
    for (int i = 0; i < 32; i++)
        cal[i] = (uint8_t)(0x30 + i);
    check(st_save(V3_OBJ_PANEL, cal, sizeof cal) == 0, "seed OBJ_PANEL calibration");
    static const uint32_t zones[][2] = {
        {0x93000u, 0x97000u}, {0xB7000u, 0xDC000u}, {0xDE000u, 0xE0000u},
        {0xE0000u, 0xFC000u}, {0xFE000u, 0xFF000u}, {0xFF000u, 0x100000u}
    };
    for (unsigned z = 0; z < sizeof(zones) / sizeof(zones[0]); z++)
        for (uint32_t a = zones[z][0]; a < zones[z][1]; a++)
            nor[a] = (uint8_t)((a * 31u + (a >> 9)) | 1u);
}

static void test_save_layout_and_wear(void)
{
    reset_flash_counters();
    seed_system_sectors();
    V3Bank b;
    boot_load(&b, NULL);

    long f0 = flash_ops;
    check(v3_bank_save(&b, &V3_IO) == 0 && flash_ops == f0, "clean SAVE performs zero flash ops");

    /* First SAVE after v1 migration: legacy OBJ_BANK copy A stays intact. */
    memset(nor, 0xFF, sizeof nor);
    reset_flash_counters();
    BankV1 v1;
    memset(&v1, 0, sizeof v1);
    v1.version = V3_BANK_VERSION_V1;
    seed_obj(V3_OBJ_BANK, &v1, sizeof v1);
    uint8_t cal[32];
    for (int i = 0; i < 32; i++)
        cal[i] = (uint8_t)(0x30 + i);
    check(st_save(V3_OBJ_PANEL, cal, sizeof cal) == 0, "seed calibration alongside v1");
    for (uint32_t a = 0xDE000u; a < 0xE0000u; a++)
        nor[a] = 0x5A;
    for (uint32_t a = 0xFF000u; a < 0x100000u; a++)
        nor[a] = 0xA5;
    reset_flash_counters();
    boot_load(&b, NULL);
    check(b.migrated == 1, "loaded v1 for SAVE test");
    memcpy(nor_snap, nor, sizeof nor);
    long er_before = erase_ops, pr_before = prog_ops, ops_before = flash_ops;
    check(v3_bank_save(&b, &V3_IO) == 1, "explicit SAVE after v1 migration returns 1");
    long d_er = erase_ops - er_before, d_pr = prog_ops - pr_before, d_ops = flash_ops - ops_before;
    printf("SAVE first after migration: erases=%ld programs=%ld total_ops=%ld\n", d_er, d_pr, d_ops);
    check(d_er == 9 && d_pr == 82 && d_ops == 91, "first migration SAVE = 9 erases + 82 programs = 91 ops");
    check(memcmp(nor + 0xFC000u, nor_snap + 0xFC000u, 0x1000u) == 0,
          "OBJ_BANK legacy copy A (0xFC000, v1 bank) byte-identical after first v3 SAVE");
    check(memcmp(nor + 0xDC000u, nor_snap + 0xDC000u, 0x4000u) == 0,
          "OBJ_PANEL + OBJ_BLE sectors (0xDC000..0xDFFF) untouched");
    check(non_group_sectors_untouched(nor_snap, nor), "all non-group/non-OBJ_BANK sectors untouched");
    check(memcmp(nor + 0x97000u, nor_snap + 0x97000u, 0x10000u) == 0,
          "set 0 group pairs (0x97000..0xA6FFF) untouched on first migration SAVE");
    V3Bank back;
    int nowrite = 0;
    check(boot_load(&back, &nowrite) == 3 && nowrite && !back.degraded && v3_bank_ram_valid(&back) &&
          user_bank_equal(&back, &b), "reboot after migration SAVE restores all 128 presets and CCs");

    /* SAVE #2 populates set 0; SAVE #3 syncs {group 3, pending group 2} to set 1. */
    for (int k = 0; k < (int)V3_GROUP_SLOTS; k++)
        pattern_patch(&b.group[2].p[k], 555u + (uint32_t)k * 19u);
    v3_bank_touch_group(&b, 2);
    check(v3_bank_save(&b, &V3_IO) == 1, "SAVE #2 populates other set");
    for (int k = 0; k < (int)V3_GROUP_SLOTS; k++)
        pattern_patch(&b.group[3].p[k], 777u + (uint32_t)k * 19u);
    v3_bank_touch_group(&b, 3);
    memcpy(nor_snap, nor, sizeof nor);
    er_before = erase_ops; pr_before = prog_ops; ops_before = flash_ops;
    check(v3_bank_save(&b, &V3_IO) == 1, "SAVE #3 returns 1");
    check(erase_ops - er_before == 3 && prog_ops - pr_before == 22 && flash_ops - ops_before == 25,
          "SAVE #3 syncs {edited group 3 + pending group 2} + manifest = 3 erases, 25 ops");
    V3Bank chk_sync;
    check(boot_load(&chk_sync, &nowrite) == 3 && nowrite && user_bank_equal(&chk_sync, &b),
          "reboot after SAVE #3 loads all synced presets");

    /* Now set 0 lags ONLY on group 3: editing group 3 again writes just that 1 group. */
    for (int k = 0; k < (int)V3_GROUP_SLOTS; k++)
        pattern_patch(&b.group[3].p[k], 888u + (uint32_t)k * 23u);
    v3_bank_touch_group(&b, 3);
    memcpy(nor_snap, nor, sizeof nor);
    er_before = erase_ops; pr_before = prog_ops; ops_before = flash_ops;
    check(v3_bank_save(&b, &V3_IO) == 1, "1 dirty group SAVE returns 1");
    d_er = erase_ops - er_before; d_pr = prog_ops - pr_before; d_ops = flash_ops - ops_before;
    printf("SAVE 1 dirty group only: erases=%ld programs=%ld total_ops=%ld\n", d_er, d_pr, d_ops);
    check(d_er == 2 && d_pr == 12 && d_ops == 14, "1 dirty group SAVE = 2 erases + 12 programs = 14 ops");
    uint32_t written_obj = v3_obj_for(b.active_set, 3);
    uint32_t changed_sectors = 0;
    for (uint32_t s = 0; s < 0x100000u; s += 0x1000u) {
        if (memcmp(nor + s, nor_snap + s, 0x1000u) != 0) {
            changed_sectors++;
            check(s == map19[written_obj] || s == map19[written_obj] + 0x1000u ||
                  s == map19[V3_OBJ_BANK] || s == map19[V3_OBJ_BANK] + 0x1000u,
                  "1 dirty group SAVE touched only group 3 and OBJ_BANK sectors");
        }
    }
    check(changed_sectors == 2, "1 dirty group SAVE changed exactly 2 sectors");
    check(boot_load(&back, &nowrite) == 3 && nowrite && user_bank_equal(&back, &b),
          "reboot after 1 dirty group SAVE loads exact state");

    /* CC-only sync pass brings group 3 tag to set 1; the following CC-only SAVE writes ONLY OBJ_BANK. */
    b.extcc[0] = 99;
    v3_bank_touch_cc(&b);
    check(v3_bank_save(&b, &V3_IO) == 1, "CC sync pass SAVE returns 1");
    b.extcc[0] = 100;
    v3_bank_touch_cc(&b);
    memcpy(nor_snap, nor, sizeof nor);
    er_before = erase_ops; pr_before = prog_ops; ops_before = flash_ops;
    check(v3_bank_save(&b, &V3_IO) == 1, "CC-only SAVE returns 1");
    check(erase_ops - er_before == 1 && prog_ops - pr_before == 2 && flash_ops - ops_before == 3,
          "CC-only SAVE = 1 erase + 2 programs = 3 ops (manifest only)");
    check(boot_load(&back, &nowrite) == 3 && nowrite && back.extcc[0] == 100 && user_bank_equal(&back, &b),
          "reboot after CC-only SAVE preserves all presets and new CC");

    v3_bank_scan_inactive_heads(&b, &V3_IO);
    check(v3_bank_save(&b, &V3_IO) == 0, "clean SAVE after head scan still zero writes");
}

/* ------------------------- 5. Exhaustive partial SAVE --------------------- */
static uint8_t nor_s1[0x100000];
static uint8_t nor_s0_buf[0x100000];
static V3Bank sw_s1, sw_boot, sw_re, sw_tmp, s0_boot, edit_bank, sess_bank;

typedef struct {
    long cut_cases, fail_cases, recoveries;
} SweepStats;

static void run_sweep(const char *name, const uint8_t *nor_s0, const V3Bank *b_s0_boot,
                      int s0_kind, const V3Bank *b_edit, long expected_clean_ops, SweepStats *st)
{
    /* Clean reference S1 from the exact same starting flash and edits. */
    memcpy(nor, nor_s0, sizeof nor);
    reset_flash_counters();
    sw_tmp = *b_edit;
    check(v3_bank_save(&sw_tmp, &V3_IO) == 1, "sweep reference clean SAVE returns 1");
    long total_ops = flash_ops;
    check(expected_clean_ops < 0 || total_ops == expected_clean_ops, "sweep clean op count matches expectation");
    memcpy(nor_s1, nor, sizeof nor);
    int nowrite = 0;
    check(boot_load(&sw_s1, &nowrite) == 3 && nowrite && !sw_s1.degraded &&
          v3_bank_ram_valid(&sw_s1) && user_bank_equal(&sw_s1, b_edit),
          "clean reference S1 loads identically after reboot");
    check(!user_bank_equal(&sw_s1, b_s0_boot), "S0 and S1 user data differ in sweep");

    /* A. True power cuts at EVERY flash erase/program op, plus one past the last op. */
    long cut_s0 = 0, cut_s1 = 0;
    for (long cut = 1; cut <= total_ops + 1; cut++) {
        memcpy(nor, nor_s0, sizeof nor);
        reset_flash_counters();
        cut_at = cut;
        sw_tmp = *b_edit;
        int rc = v3_bank_save(&sw_tmp, &V3_IO);
        int did_cut = cut_reached;
        cut_at = 0;
        cut_reached = 0;
        if (cut <= total_ops) {
            check(did_cut && rc < 0, "power cut at op <= total_ops makes SAVE report failure");
            check(user_bank_equal(&sw_tmp, b_edit) && (sw_tmp.dirty || sw_tmp.migrated) &&
                  v3_bank_ram_valid(&sw_tmp), "cut SAVE keeps RAM edits and dirty flag");
        }
        check(non_group_sectors_untouched(nor_s0, nor), "power cut never touches non-group/BANK sectors");

        int kind = boot_load(&sw_boot, &nowrite);
        check(nowrite && v3_bank_ram_valid(&sw_boot) && !sw_boot.degraded,
              "boot after power cut never writes flash, never partially degrades bank");
        if (cut <= total_ops) {
            if (user_bank_equal(&sw_boot, b_s0_boot))
                cut_s0++;
            check(user_bank_equal(&sw_boot, b_s0_boot) && kind == s0_kind,
                  "boot after cut before manifest commit loads S0 exactly");
        } else {
            if (user_bank_equal(&sw_boot, &sw_s1))
                cut_s1++;
            check(user_bank_equal(&sw_boot, &sw_s1) && kind == 3,
                  "boot past manifest commit loads S1 exactly");
        }

        /* Explicit SAVE retry after power-cycle recovery must reach full S1. */
        apply_user_edits(&sw_boot, b_edit);
        check(v3_bank_save(&sw_boot, &V3_IO) == 1, "SAVE after power-cut recovery succeeds");
        check(boot_load(&sw_re, &nowrite) == 3 && nowrite && !sw_re.degraded &&
              user_bank_equal(&sw_re, &sw_s1), "reboot after recovery SAVE holds full S1");
        st->recoveries++;
    }
    check(cut_s0 == total_ops && cut_s1 == 1, "cut sweep: every cut loads S0, uncut run loads S1");

    /* B. Flash I/O errors at EVERY flash op: immediate abort, S0 on flash, retry works. */
    for (long fail = 1; fail <= total_ops; fail++) {
        memcpy(nor, nor_s0, sizeof nor);
        reset_flash_counters();
        fail_at = fail;
        sw_tmp = *b_edit;
        int rc = v3_bank_save(&sw_tmp, &V3_IO);
        fail_at = 0;
        check(rc < 0, "injected flash I/O failure makes SAVE return error");
        check(flash_ops == fail, "SAVE aborts immediately on failed flash op (no extra flash ops)");
        check(user_bank_equal(&sw_tmp, b_edit) && (sw_tmp.dirty || sw_tmp.migrated) &&
              v3_bank_ram_valid(&sw_tmp), "failed SAVE preserves RAM edits and dirty flag");
        check(non_group_sectors_untouched(nor_s0, nor), "failed SAVE leaves non-group/BANK sectors untouched");

        check(boot_load(&sw_boot, &nowrite) == s0_kind && nowrite && !sw_boot.degraded &&
              v3_bank_ram_valid(&sw_boot) && user_bank_equal(&sw_boot, b_s0_boot),
              "reboot after failed SAVE loads previous S0 exactly");

        /* Retry without reboot from RAM that kept dirty. */
        check(v3_bank_save(&sw_tmp, &V3_IO) == 1, "in-session SAVE retry after failure succeeds");
        check(boot_load(&sw_re, &nowrite) == 3 && nowrite && !sw_re.degraded &&
              user_bank_equal(&sw_re, &sw_s1), "reboot after in-session retry loads S1");

        /* Also retry after a fresh boot from post-failure flash. */
        apply_user_edits(&sw_boot, b_edit);
        check(v3_bank_save(&sw_boot, &V3_IO) == 1, "SAVE after reboot from failed-SAVE flash succeeds");
        check(boot_load(&sw_re, &nowrite) == 3 && nowrite && !sw_re.degraded &&
              user_bank_equal(&sw_re, &sw_s1), "reboot after post-reboot retry loads S1");
        st->recoveries += 2;
        st->fail_cases++;
    }
    st->cut_cases += total_ops + 1;
    printf("sweep %-22s clean_ops=%ld cut_runs=%ld fail_runs=%ld ok (S0 loads=%ld, S1 uncut loads=%ld)\n",
           name, total_ops, total_ops + 1, total_ops, cut_s0, cut_s1);
}

static void test_partial_save_sweeps(SweepStats *tot)
{
    /* S_A: legacy v1 in OBJ_BANK -> first v3 SAVE interrupted at every flash op. */
    memset(nor, 0xFF, sizeof nor);
    reset_flash_counters();
    BankV1 v1;
    memset(&v1, 0, sizeof v1);
    v1.version = V3_BANK_VERSION_V1;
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
    seed_obj(V3_OBJ_BANK, &v1, sizeof v1);
    memcpy(nor_s0_buf, nor, sizeof nor);
    int s0_kind = boot_load(&s0_boot, NULL);
    edit_bank = s0_boot;
    edit_bank.group[0].p[0].v[MIX][0] = 88;
    v3_bank_touch_group(&edit_bank, 0);
    run_sweep("legacy-v1-first-save", nor_s0_buf, &s0_boot, s0_kind, &edit_bank, 91, tot);

    /* S_B: legacy v2 in OBJ_BANK with custom CCs -> first v3 SAVE. */
    memset(nor, 0xFF, sizeof nor);
    reset_flash_counters();
    Bank v2;
    bank_defaults(&v2);
    v2.slot[1].v[INDEX][0] = 41;
    v2.extcc[0] = 14; v2.extcc[3] = 119;
    seed_obj(V3_OBJ_BANK, &v2, sizeof v2);
    memcpy(nor_s0_buf, nor, sizeof nor);
    s0_kind = boot_load(&s0_boot, NULL);
    edit_bank = s0_boot;
    edit_bank.group[0].p[1].fx[V3_FX_CH_MIX] = 33;
    edit_bank.extcc[2] = 70;
    v3_bank_touch_group(&edit_bank, 0);
    v3_bank_touch_cc(&edit_bank);
    run_sweep("legacy-v2-first-save", nor_s0_buf, &s0_boot, s0_kind, &edit_bank, 91, tot);

    /* S_C: cold v3 S0 committed once (fresh boot before edit), all 8 groups + CC changed. */
    memset(nor, 0xFF, sizeof nor);
    reset_flash_counters();
    boot_load(&sess_bank, NULL);
    for (uint32_t g = 0; g < V3_GROUPS; g++)
        for (int k = 0; k < (int)V3_GROUP_SLOTS; k++)
            pattern_patch(&sess_bank.group[g].p[k], 1000u + g * 501u + (uint32_t)k * 13u);
    sess_bank.extcc[0] = 7; sess_bank.extcc[3] = 118;
    sess_bank.dirty = 1;
    sess_bank.group_dirty = 0xFFu;
    check(v3_bank_save(&sess_bank, &V3_IO) == 1, "S_C setup first v3 save");
    memcpy(nor_s0_buf, nor, sizeof nor);
    s0_kind = boot_load(&s0_boot, NULL);
    edit_bank = s0_boot;
    for (uint32_t g = 0; g < V3_GROUPS; g++)
        for (int k = 0; k < (int)V3_GROUP_SLOTS; k++)
            pattern_patch(&edit_bank.group[g].p[k], 50000u + g * 733u + (uint32_t)k * 29u);
    edit_bank.extcc[1] = 91;
    for (uint32_t g = 0; g < V3_GROUPS; g++)
        v3_bank_touch_group(&edit_bank, g);
    v3_bank_touch_cc(&edit_bank);
    run_sweep("cold-v3-all-groups", nor_s0_buf, &s0_boot, s0_kind, &edit_bank, 91, tot);

    /* S_D and S_E: warm session cache -> dirty-only and CC-only SAVEs interrupted. */
    memset(nor, 0xFF, sizeof nor);
    reset_flash_counters();
    boot_load(&sess_bank, NULL);
    for (uint32_t g = 0; g < V3_GROUPS; g++)
        for (int k = 0; k < (int)V3_GROUP_SLOTS; k++)
            pattern_patch(&sess_bank.group[g].p[k], 2000u + g * 401u + (uint32_t)k * 17u);
    sess_bank.dirty = 1;
    sess_bank.group_dirty = 0xFFu;
    check(v3_bank_save(&sess_bank, &V3_IO) == 1, "warm setup SAVE 1");
    pattern_patch(&sess_bank.group[2].p[1], 99999u);
    v3_bank_touch_group(&sess_bank, 2);
    /* Target of SAVE 2 is set 0 (never written): unknown flash_gen writes all 8 groups there. */
    check(v3_bank_save(&sess_bank, &V3_IO) == 1, "warm setup SAVE 2");
    /* Both sets now have known flash_gen in sess_bank. */
    memcpy(nor_s0_buf, nor, sizeof nor);
    s0_kind = boot_load(&s0_boot, NULL);
    check(user_bank_equal(&sess_bank, &s0_boot), "warm session RAM user data matches committed S0");

    edit_bank = sess_bank;
    for (int k = 0; k < (int)V3_GROUP_SLOTS; k++) {
        pattern_patch(&edit_bank.group[0].p[k], 70001u + (uint32_t)k);
        pattern_patch(&edit_bank.group[7].p[k], 80001u + (uint32_t)k);
    }
    edit_bank.group_dirty = (1u << 0) | (1u << 7);
    edit_bank.dirty = 1;
    run_sweep("warm-dirty-groups", nor_s0_buf, &s0_boot, s0_kind, &edit_bank, 36, tot);

    edit_bank = sess_bank;
    edit_bank.extcc[0] = 42;
    edit_bank.extcc[1] = 43;
    v3_bank_touch_cc(&edit_bank);
    run_sweep("warm-cc-or-sync", nor_s0_buf, &s0_boot, s0_kind, &edit_bank, 14, tot);

    /* S_F: session fully synced after clean S1 commit (sw_s1 not session; run two CC saves in session). */
    edit_bank = sess_bank;
    edit_bank.extcc[0] = 55;
    v3_bank_touch_cc(&edit_bank);
    check(v3_bank_save(&edit_bank, &V3_IO) == 1, "CC sync before pure CC sweep");
    /* Snapshot flash after this sync as S0 base, and edit CC again on clean boot session cache: */
    memcpy(nor_s0_buf, nor, sizeof nor);
    s0_kind = boot_load(&s0_boot, NULL);
    edit_bank.extcc[0] = 56;
    v3_bank_touch_cc(&edit_bank);
    run_sweep("warm-pure-cc", nor_s0_buf, &s0_boot, s0_kind, &edit_bank, 3, tot);
}

int main(void)
{
    SweepStats sw = {0, 0, 0};
    test_sizes_and_map();
    test_domains_exhaustive();
    test_migration_and_render();
    test_save_layout_and_wear();
    test_partial_save_sweeps(&sw);
    printf("totals: checks=%ld failures=%ld power_cut_cases=%ld write_error_cases=%ld "
           "recovery_saves_verified=%ld\n",
           checks, failures, sw.cut_cases, sw.fail_cases, sw.recoveries);
    if (failures) {
        printf("BUDGET_V3_HOST FAIL\n");
        return 1;
    }
    printf("BUDGET_V3_HOST PASS\n");
    return 0;
}
