/* V2 parameter model, v1 migration, validation, and v1 rendering reference. */
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "engine.c"

_Static_assert(sizeof(PatchV1) == 68, "v1 patch layout");
_Static_assert(sizeof(BankV1) == 276, "v1 bank layout");
_Static_assert(sizeof(Patch) == PARAMS * 4 + GLOBALS, "v2 patch has no padding");
_Static_assert(sizeof(Bank) == 4 + 4 * sizeof(Patch) + 4, "v2 bank has no padding");

static uint64_t hash_render(const Patch *p)
{
    engine_init(p);
    engine_note(1, 60, 100);
    int32_t lr[2 * APP_BLOCK];
    uint64_t h = 1469598103934665603ull;
    for (int b = 0; b < 300; b++) {
        if (b == 150)
            engine_note(1, 60, 0);
        engine_render(lr, APP_BLOCK, 4096);
        for (int i = 0; i < (int)(2 * APP_BLOCK); i++) {
            h ^= (uint32_t)lr[i];
            h *= 1099511628211ull;
        }
    }
    return h;
}

static void check_defaults(const Patch *p)
{
    for (int j = 0; j < PARAMS; j++)
        for (int i = 0; i < 4; i++) {
            if (j == PM_MOD_SRC)
                assert(p->v[j][i] == NONE);
            else if (j == PM_MOD)
                assert(p->v[j][i] == 0);
            else
                assert(p->v[j][i] == 0);
        }
    assert(p->g[FILTER_ON] == 0);
    assert(p->g[FILTER_MODEL] == FILTER_K35);
    assert(p->g[CUTOFF] == 100);
    assert(p->g[RESONANCE] == 0 && p->g[DRIVE] == 0);
    for (int i = 0; i < 4; i++) {
        assert(p->g[CUT1_SRC + i] == NONE);
        assert(p->g[CUT1_DEPTH + i] == 0);
    }
    assert(p->g[ENV_MODE] == ENV_NORMAL);
    assert(p->g[PLAY_MODE] == PLAY_POLY);
    assert(p->g[STEAL_MODE] == STEAL_OLDEST);
    assert(p->g[LEGATO] == 0 && p->g[GLIDE] == 0 && p->g[SPREAD] == 0);
    assert(p->g[BEND_RANGE] == 2);
    assert(p->g[BEND_TARGETS] == 15);
}

static void expect_invalid(Bank *b)
{
    assert(!bank_valid(b));
    uint8_t raw[sizeof(Bank)];
    memcpy(raw, b, sizeof raw);
    Bank out;
    memset(&out, 0xA5, sizeof out);
    assert(bank_decode(&out, raw, sizeof raw) == 0);
    assert(((uint8_t *)&out)[0] == 0xA5); /* failure leaves the output alone */
}

static void v1_fill(BankV1 *old)
{
    static const int8_t lo[17] = {-100, 0, 0, -100, 0, 0, 0, 0, 0, -99, 0, 0, 0, 0, 0, 0, 0};
    static const int8_t hi[17] = {100, 12, 100, 100, 12, 4, 5, 100, 18, 99, 100, 100, 100, 100, 100, 3, 1};
    old->version = BANK_VERSION_V1;
    for (int k = 0; k < 4; k++)
        for (int j = 0; j < 17; j++)
            for (int i = 0; i < 4; i++) {
                unsigned span = (unsigned)(hi[j] - lo[j] + 1);
                unsigned pick = (unsigned)(k * 71 + j * 37 + i * 13 + 5) % span;
                old->slot[k].v[j][i] = (int8_t)(lo[j] + (int)pick);
            }
}

static uint32_t crc32(const uint8_t *p, uint32_t n)
{
    uint32_t c = 0xFFFFFFFFu;
    for (uint32_t i = 0; i < n; i++) {
        c ^= p[i];
        for (int k = 0; k < 8; k++)
            c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
    }
    return ~c;
}

static void wr32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static void write_flash(const char *dir, const char *name, const void *payload, uint32_t len)
{
    static uint8_t img[0x100000];
    memset(img, 0xFF, sizeof img);
    uint8_t *h = img + 0xFC000; /* APP_STORE_MAP[OBJ_BANK] */
    wr32(h, 0x30583058u);       /* host flash image magic */
    h[4] = (uint8_t)OBJ_BANK;
    h[5] = h[6] = h[7] = 0;
    wr32(h + 8, 1); /* copy A, sequence 1 */
    wr32(h + 12, len);
    memcpy(h + 256, payload, len);
    wr32(h + 16, crc32(h + 256, len));
    wr32(h + 28, crc32(h, 28));
    char path[512];
    snprintf(path, sizeof path, "%s/%s", dir, name);
    FILE *f = fopen(path, "wb");
    assert(f != NULL);
    assert(fwrite(img, 1, sizeof img, f) == sizeof img);
    assert(fclose(f) == 0);
}

/* Multi-object 1 MiB flash image helpers (storage.c X0X0 copy-A records) for host flash_load fixtures. */
static void img_put_object(uint8_t *img, uint32_t obj, const void *payload, uint32_t len, uint32_t seq)
{
    static const uint32_t map[OBJ_NOBJ] = APP_STORE_MAP;
    assert(obj < OBJ_NOBJ && len <= 3840u && seq >= 1u);
    uint8_t *h = img + map[obj]; /* copy A; copy B left erased (0xFF) */
    memset(h, 0xFF, 0x1000u);
    wr32(h, 0x30583058u);
    h[4] = (uint8_t)obj; h[5] = (uint8_t)(obj >> 8); h[6] = h[7] = 0;
    wr32(h + 8, seq);
    wr32(h + 12, len);
    memcpy(h + 256, payload, len);
    wr32(h + 16, crc32(h + 256, len));
    wr32(h + 28, crc32(h, 28));
}

static void write_image(const char *dir, const char *name, const uint8_t *img)
{
    char path[512];
    snprintf(path, sizeof path, "%s/%s", dir, name);
    FILE *f = fopen(path, "wb");
    assert(f != NULL);
    assert(fwrite(img, 1, 0x100000u, f) == 0x100000u);
    assert(fclose(f) == 0);
}

int main(int argc, char **argv)
{
    Patch p;
    patch_defaults(&p);
    check_defaults(&p);
    assert(patch_valid(&p));
    /* Lot 6 factory sounds: each valid and matching its listening intention. */
    Patch f0, f1, f2, f3;
    factory(&f0, 0);
    factory(&f1, 1);
    factory(&f2, 2);
    factory(&f3, 3);
    Patch *fs[4] = {&f0, &f1, &f2, &f3};
    for (int k = 0; k < 4; k++)
        assert(patch_valid(fs[k]));
    /* GLASS: initial index 32, open K35, velocity on index, key tracking. */
    assert(f0.v[INDEX][0] == 32);
    assert(f0.g[FILTER_ON] == 1 && f0.g[FILTER_MODEL] == FILTER_K35);
    assert(f0.g[CUTOFF] >= 80 && f0.g[CUTOFF] <= 95);
    assert(f0.g[CUT1_SRC] == KEY && f0.g[CUT1_DEPTH] > 0);
    assert(f0.v[PM_MOD_SRC][0] == VEL && f0.v[PM_MOD][0] == 100);
    /* FLINT: mono Ladder bass, Snappy envelope, legato and short glide. */
    assert(f1.g[FILTER_ON] == 1 && f1.g[FILTER_MODEL] == FILTER_LADDER);
    assert(f1.g[ENV_MODE] == ENV_SNAPPY);
    assert(f1.g[PLAY_MODE] == PLAY_MONO && f1.g[LEGATO] == 1);
    assert(f1.g[GLIDE] > 0 && glide_ms(f1.g[GLIDE]) <= 50);
    /* MIST: stereo Analog pad, K35 driven by L1 and X1, alternating PD pair. */
    assert(f2.g[FILTER_ON] == 1 && f2.g[FILTER_MODEL] == FILTER_K35);
    assert(f2.g[ENV_MODE] == ENV_ANALOG && f2.g[SPREAD] > 0);
    assert(f2.g[CUT1_SRC] == L1 && f2.g[CUT1_DEPTH] != 0);
    assert(f2.g[CUT2_SRC] == X1 && f2.g[CUT2_DEPTH] != 0);
    assert(f2.v[WAVE_A][0] == SAW && f2.v[WAVE_B][0] == SQUARE);
    assert(f2.v[PD_SRC][0] == L1);
    /* SINE: neutral single operator, filter off, A4 = 440 Hz (ratio 1.00). */
    assert(f3.g[FILTER_ON] == 0);
    assert(f3.v[INDEX][0] == 0 && f3.v[AMOUNT][0] == 0);
    assert(f3.v[PM_MOD_SRC][0] == NONE && f3.v[PM_MOD][0] == 0);
    assert(f3.v[MIX][0] > 0 && f3.v[MIX][1] == 0 && f3.v[MIX][2] == 0 && f3.v[MIX][3] == 0);
    assert(f3.v[RATIO][0] == 3 && f3.v[FINE][0] == 0);
    for (int g = 0; g < GLOBALS; g++)
        assert(f3.g[g] == p.g[g]);

    /* Each factory sound plays without a controller, stays at a balanced
       level, and returns to silence after note off. */
    static const int end_block[4] = {173, 173, 1034, 173};
    double rms[4], rmin = 1., rmax = 0.;
    for (int k = 0; k < 4; k++) {
        Patch p;
        factory(&p, k);
        engine_init(&p);
        engine_note(1, 60, 100);
        double sum = 0.;
        int peak = 0, n = 0;
        for (int b = 0; b < 172; b++) {
            int32_t lr[2 * APP_BLOCK];
            engine_render(lr, APP_BLOCK, 4096);
            for (int i = 0; i < (int)(2 * APP_BLOCK); i++)
                assert(abs(lr[i]) <= 8388607);
            for (int i = 0; i < (int)APP_BLOCK; i++) {
                double l = lr[2 * i], r = lr[2 * i + 1];
                sum += l * l + r * r;
                if (abs(lr[2 * i]) > peak)
                    peak = abs(lr[2 * i]);
                if (abs(lr[2 * i + 1]) > peak)
                    peak = abs(lr[2 * i + 1]);
                n += 2;
            }
        }
        rms[k] = sqrt(sum / n) / 8388607.0;
        if (rms[k] < rmin)
            rmin = rms[k];
        if (rms[k] > rmax)
            rmax = rms[k];
        assert(rms[k] > 0.06 && rms[k] < 0.20);
        assert(peak > 8388607 / 20 && peak < 8388607 * 9 / 10);
        engine_note(1, 60, 0);
        int ended = -1;
        for (int b = 0; b < end_block[k]; b++) {
            int32_t lr[2 * APP_BLOCK];
            engine_render(lr, APP_BLOCK, 4096);
            int maxv = 0;
            for (int i = 0; i < (int)(2 * APP_BLOCK); i++)
                if (abs(lr[i]) > maxv)
                    maxv = abs(lr[i]);
            if (maxv <= 2 && engine_count() == 0) {
                ended = b;
                break;
            }
        }
        assert(ended >= 0 && ended < end_block[k]);
    }
    assert(rmax / rmin < 1.8);

    Bank d;
    bank_defaults(&d);
    assert(d.version == BANK_VERSION);
    assert(bank_valid(&d));
    static const uint8_t cc0[4] = BANK_CC_DEFAULT;
    for (int i = 0; i < 4; i++)
        assert(d.extcc[i] == cc0[i]);

    /* Every operator parameter: min and max accepted, one beyond refused. */
    Patch lo = p, hi = p;
    for (int j = 0; j < PARAMS; j++)
        for (int i = 0; i < 4; i++) {
            lo.v[j][i] = minimum[j];
            hi.v[j][i] = maximum[j];
        }
    assert(patch_valid(&lo));
    assert(patch_valid(&hi));
    for (int j = 0; j < PARAMS; j++) {
        Patch q = p;
        q.v[j][0] = (int8_t)(minimum[j] - 1);
        assert(!patch_valid(&q));
        q.v[j][0] = (int8_t)(maximum[j] + 1);
        assert(!patch_valid(&q));
        q = p;
        q.v[j][0] = minimum[j];
        assert(patch_valid(&q));
        q.v[j][0] = maximum[j];
        assert(patch_valid(&q));
    }
    /* Every per-sound setting: min and max accepted, one beyond refused. */
    Patch gl = p, gh = p;
    for (int j = 0; j < GLOBALS; j++) {
        gl.g[j] = gminimum[j];
        gh.g[j] = gmaximum[j];
    }
    assert(patch_valid(&gl));
    assert(patch_valid(&gh));
    for (int j = 0; j < GLOBALS; j++) {
        Patch q = p;
        q.g[j] = (int8_t)(gminimum[j] - 1);
        assert(!patch_valid(&q));
        q.g[j] = (int8_t)(gmaximum[j] + 1);
        assert(!patch_valid(&q));
        q = p;
        q.g[j] = gminimum[j];
        assert(patch_valid(&q));
        q.g[j] = gmaximum[j];
        assert(patch_valid(&q));
    }
    /* Control-only destinations reject the audio oscillators. */
    Patch s = p;
    s.v[PM_MOD_SRC][0] = O1;
    assert(!patch_valid(&s));
    for (int src = NONE; src <= X4; src++) {
        s = p;
        s.v[PM_MOD_SRC][1] = (int8_t)src;
        assert(patch_valid(&s) == (src == NONE || src >= E1));
        s.g[CUT1_SRC] = (int8_t)src;
        s.g[CUT3_SRC] = (int8_t)src;
        assert(patch_valid(&s) == (src == NONE || src >= E1));
    }

    /* Valid v2 round trip, including new fields and bank CCs. */
    Bank v = d;
    Patch *vp = &v.slot[2];
    vp->v[PM_MOD_SRC][1] = VEL;
    vp->v[PM_MOD][1] = 100;
    vp->v[PM_MOD_SRC][2] = KEY;
    vp->v[PM_MOD][2] = -100;
    vp->g[FILTER_ON] = 1;
    vp->g[FILTER_MODEL] = FILTER_LADDER;
    vp->g[CUTOFF] = 0;
    vp->g[RESONANCE] = 100;
    vp->g[DRIVE] = 100;
    vp->g[CUT1_SRC] = KEY;
    vp->g[CUT1_DEPTH] = 100;
    vp->g[CUT2_SRC] = E2;
    vp->g[CUT2_DEPTH] = -100;
    vp->g[CUT3_SRC] = X4;
    vp->g[CUT3_DEPTH] = 50;
    vp->g[ENV_MODE] = ENV_ANALOG;
    vp->g[PLAY_MODE] = PLAY_MONO;
    vp->g[STEAL_MODE] = STEAL_QUIETEST;
    vp->g[LEGATO] = 1;
    vp->g[GLIDE] = 100;
    vp->g[SPREAD] = 100;
    vp->g[BEND_RANGE] = 48;
    vp->g[BEND_TARGETS] = 5;
    v.extcc[0] = 0;
    v.extcc[1] = 7;
    v.extcc[2] = 64;
    v.extcc[3] = 119;
    assert(bank_valid(&v));
    uint8_t raw[sizeof(Bank)];
    memcpy(raw, &v, sizeof raw);
    Bank back;
    memset(&back, 0, sizeof back);
    assert(bank_decode(&back, raw, sizeof raw) == 1);
    assert(memcmp(&back, &v, sizeof v) == 0);

    /* Corruption and out-of-domain values in v2. */
    static Bank bad;
    bad = d;
    bad.version = 0x50525303u;
    expect_invalid(&bad);
    for (int i = 0; i < 4; i++) {
        bad = d;
        bad.extcc[i] = 120;
        expect_invalid(&bad);
        bad.extcc[i] = 255;
        expect_invalid(&bad);
        bad.extcc[i] = 119;
        assert(bank_valid(&bad));
    }
    bad = d;
    bad.slot[0].v[RATIO][0] = 19;
    expect_invalid(&bad);
    bad = d;
    bad.slot[1].v[PM_MOD][0] = 101;
    expect_invalid(&bad);
    bad = d;
    bad.slot[3].v[PM_MOD_SRC][2] = O3;
    expect_invalid(&bad);
    /* Lot 2: PM Source accepts the full catalogue; PD keeps the v1 set. */
    for (int src = NONE; src <= X4; src++) {
        bad = d;
        bad.slot[0].v[PM_SRC][0] = (int8_t)src;
        assert(bank_valid(&bad));
        bad = d;
        bad.slot[0].v[PD_SRC][0] = (int8_t)src;
        assert(bank_valid(&bad) == (src <= L4));
    }
    bad = d;
    bad.slot[0].v[PM_SRC][0] = (int8_t)(X4 + 1);
    expect_invalid(&bad);
    bad = d;
    bad.slot[0].v[PD_SRC][0] = VEL;
    expect_invalid(&bad);
    bad = d;
    bad.slot[2].g[FILTER_MODEL] = 2;
    expect_invalid(&bad);
    bad = d;
    bad.slot[2].g[CUT2_SRC] = O4;
    expect_invalid(&bad);
    bad = d;
    bad.slot[2].g[ENV_MODE] = 3;
    expect_invalid(&bad);
    bad = d;
    bad.slot[2].g[BEND_RANGE] = 49;
    expect_invalid(&bad);
    bad = d;
    bad.slot[2].g[BEND_TARGETS] = 16;
    expect_invalid(&bad);
    /* Wrong size. */
    Bank dst;
    memset(&dst, 0x5A, sizeof dst);
    assert(bank_decode(&dst, raw, sizeof raw - 1) == 0);
    uint8_t longer[sizeof(Bank) + 1];
    memcpy(longer, raw, sizeof raw);
    longer[sizeof raw] = 0;
    assert(bank_decode(&dst, longer, sizeof longer) == 0);
    assert(((uint8_t *)&dst)[0] == 0x5A);

    /* v1 migration: all four modified sounds preserved, new fields neutral. */
    BankV1 old;
    v1_fill(&old);
    uint8_t oldraw[sizeof(BankV1)];
    memcpy(oldraw, &old, sizeof oldraw);
    Bank migrated;
    memset(&migrated, 0, sizeof migrated);
    assert(bank_decode(&migrated, oldraw, sizeof oldraw) == 2);
    assert(migrated.version == BANK_VERSION);
    assert(bank_valid(&migrated));
    for (int i = 0; i < 4; i++)
        assert(migrated.extcc[i] == cc0[i]);
    for (int k = 0; k < 4; k++) {
        for (int j = 0; j < 17; j++)
            for (int i = 0; i < 4; i++)
                assert(migrated.slot[k].v[j][i] == old.slot[k].v[j][i]);
        for (int i = 0; i < 4; i++) {
            assert(migrated.slot[k].v[PM_MOD_SRC][i] == NONE);
            assert(migrated.slot[k].v[PM_MOD][i] == 0);
        }
        for (int g = 0; g < GLOBALS; g++)
            assert(migrated.slot[k].g[g] == p.g[g]);
    }
    /* v1 invalid: bad size, bad version, out-of-range field/source. */
    assert(bank_decode(&dst, oldraw, sizeof oldraw - 1) == 0);
    uint8_t oldlonger[sizeof(BankV1) + 1];
    memcpy(oldlonger, oldraw, sizeof oldraw);
    oldlonger[sizeof oldraw] = 0;
    assert(bank_decode(&dst, oldlonger, sizeof oldlonger) == 0);
    BankV1 obad = old;
    obad.version = 0x50525300u;
    assert(bank_decode(&dst, &obad, sizeof obad) == 0);
    obad = old;
    obad.slot[2].v[INDEX][1] = 101;
    assert(bank_decode(&dst, &obad, sizeof obad) == 0);
    obad = old;
    obad.slot[1].v[PM_SRC][0] = VEL;
    assert(bank_decode(&dst, &obad, sizeof obad) == 0);
    obad = old;
    obad.slot[3].v[DEPTH][3] = -101;
    assert(bank_decode(&dst, &obad, sizeof obad) == 0);

    /* Rendering reference captured from the v1 engine before lot 1. The
       four old factory presets are kept as fixture data, independent of
       the new factory: migration must reproduce their exact v1 hashes. */
    assert(hash_render(&migrated.slot[0]) == 0x02c61bcbc2694dedull);
    static const int8_t old_factory[4][17][4] = {
        {{32, 0, 18, 0}, {2, 3, 4, 1}, {9, 0, 12, 0}, {0, 0, 0, 0}, {6, 10, 8, 12},
         {0, 1, 4, 2}, {5, 5, 5, 5}, {76, 0, 32, 0}, {3, 7, 3, 11}, {0, 0, 4, 0},
         {4, 1, 7, 1}, {72, 59, 68, 48}, {61, 15, 28, 5}, {61, 48, 58, 43},
         {39, 54, 47, 63}, {0, 1, 0, 1}, {0, 0, 0, 0}},
        {{44, 0, 18, 0}, {2, 3, 4, 1}, {35, 0, 12, 0}, {50, 0, 0, 0}, {6, 10, 8, 12},
         {0, 1, 4, 2}, {5, 5, 5, 5}, {76, 0, 32, 0}, {1, 3, 1, 11}, {0, 0, 4, 0},
         {4, 1, 7, 1}, {72, 59, 68, 48}, {61, 15, 28, 5}, {28, 48, 31, 43},
         {39, 54, 47, 63}, {0, 1, 0, 1}, {0, 0, 0, 0}},
        {{12, 0, 18, 0}, {2, 3, 4, 1}, {43, 0, 12, 0}, {28, 0, 47, 0}, {9, 10, 8, 12},
         {0, 1, 4, 2}, {1, 5, 5, 5}, {76, 0, 32, 0}, {3, 7, 3, 11}, {0, 0, 4, 0},
         {55, 1, 59, 1}, {72, 59, 68, 48}, {61, 15, 28, 5}, {81, 48, 58, 43},
         {39, 54, 47, 63}, {0, 1, 0, 1}, {0, 0, 0, 0}},
        {{0, 0, 0, 0}, {2, 3, 4, 1}, {0, 0, 12, 0}, {0, 0, 0, 0}, {6, 10, 8, 12},
         {0, 1, 4, 2}, {5, 5, 5, 5}, {76, 0, 0, 0}, {3, 7, 3, 11}, {0, 0, 4, 0},
         {4, 1, 7, 1}, {72, 59, 68, 48}, {100, 15, 28, 5}, {61, 48, 58, 43},
         {39, 54, 47, 63}, {0, 1, 0, 1}, {0, 0, 0, 0}},
    };
    BankV1 oldf;
    oldf.version = BANK_VERSION_V1;
    memcpy(oldf.slot, old_factory, sizeof oldf.slot);
    Bank oldfm;
    assert(bank_decode(&oldfm, &oldf, sizeof oldf) == 2);
    static const uint64_t old_hash[4] = {
        0xb9ee68d2039bf70full, 0xfb554bc67cc3c463ull,
        0x148b13b83523dba9ull, 0xa6181a6454e52e31ull,
    };
    for (int k = 0; k < 4; k++)
        assert(hash_render(&oldfm.slot[k]) == old_hash[k]);

    if (argc > 1) {
        write_flash(argv[1], "v1flash.bin", &old, sizeof old);
        Bank badflash;
        bank_defaults(&badflash);
        badflash.slot[0].v[RATIO][0] = 99;
        write_flash(argv[1], "badflash.bin", &badflash, sizeof badflash);
        /* Oversized object whose first sizeof(Bank) bytes are a valid v2 bank. */
        Bank longbank;
        bank_defaults(&longbank);
        longbank.slot[0].v[INDEX][0] = 77;
        longbank.extcc[0] = 33;
        assert(bank_valid(&longbank));
        uint8_t longpayload[sizeof(Bank) + 1];
        memcpy(longpayload, &longbank, sizeof(longbank));
        longpayload[sizeof(longbank)] = 0x5A;
        write_flash(argv[1], "longflash.bin", longpayload, sizeof longpayload);

        /* P2.1: valid v2 bank (396 B) with custom CCs for explicit v2 -> v4 host migration test. */
        Bank v2ok;
        bank_defaults(&v2ok);
        v2ok.slot[0].v[INDEX][0] = 63;
        v2ok.slot[1].v[INDEX][0] = -31;
        v2ok.extcc[0] = 3; v2ok.extcc[1] = 44; v2ok.extcc[2] = 101; v2ok.extcc[3] = 118;
        assert(bank_valid(&v2ok));
        write_flash(argv[1], "v2flash.bin", &v2ok, sizeof v2ok);

        /* P2.1: native v3 banks with active_set = 0 and active_set = 1. Both v3 group sets are
         * populated on flash: active set with patterned 128 sounds and custom CCs, inactive set
         * with stale valid v3 groups (INDEX[0] = 95) to prove they are never loaded as active. */
        for (uint32_t aset = 0; aset < 2; aset++) {
            static uint8_t img[0x100000];
            memset(img, 0xFF, sizeof img);
            ManifestV3 m3;
            memset(&m3, 0, sizeof m3);
            m3.version = BANK_VERSION_V3;
            m3.bytes = sizeof m3;
            m3.active_set = aset;
            m3.gen = 500u + aset * 20u;
            m3.extcc[0] = 7; m3.extcc[1] = 19; m3.extcc[2] = 73; m3.extcc[3] = 118;
            for (uint32_t g = 0; g < BANK_GROUPS; g++)
                m3.group_gen[g] = 40u + 3u * g + aset;
            for (uint32_t set = 0; set < BANK_SETS; set++) {
                for (uint32_t g = 0; g < BANK_GROUPS; g++) {
                    GroupObjV3 go;
                    go.h.magic = GROUP_MAGIC_V3;
                    go.h.version = (uint16_t)GROUP_FORMAT_VERSION_V3;
                    go.h.group = (uint16_t)g;
                    go.h.set = set;
                    go.h.gen = set == aset ? m3.group_gen[g] : 300u + g;
                    for (int k = 0; k < GROUP_SLOTS; k++) {
                        patch_v3_defaults(&go.p[k]);
                        uint32_t s = g * GROUP_SLOTS + (uint32_t)k;
                        if (set == aset) {
                            go.p[k].v[INDEX][0] = (int8_t)((int)(s % 101u) - 50);
                            go.p[k].g[CUTOFF] = (int8_t)(20 + (s % 71u));
                            go.p[k].msrc[0][0] = L2;
                            go.p[k].mdepth[0][0] = 9;
                        } else {
                            go.p[k].v[INDEX][0] = 95; /* stale inactive-set value */
                        }
                        assert(patch_v3_valid(&go.p[k]));
                    }
                    if (set == aset && g == 0) {
                        memcpy(go.p[0].name, "V3S0    ", 8);
                        go.p[0].v[INDEX][0] = -50;
                    }
                    if (set == aset && g == 7) {
                        memcpy(go.p[15].name, "V3LAST  ", 8);
                        go.p[15].v[INDEX][0] = -88;
                        go.p[15].g[CUTOFF] = 67;
                    }
                    img_put_object(img, 3u + 8u * set + g, &go, sizeof go, set == aset ? 2u : 1u);
                }
            }
            img_put_object(img, OBJ_BANK, &m3, sizeof m3, 3u);
            write_image(argv[1], aset == 0 ? "v3flash0.bin" : "v3flash1.bin", img);
        }
    }
    printf("OK. Patch %zu B, bank %zu B, v1 migrated and v2 validated\n", sizeof(Patch), sizeof(Bank));
    return 0;
}
