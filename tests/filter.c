/* Lot 3: K35 and Moog ladder port, per-voice integration and filter bank.
 * Includes an independent float32 reference transcribed from
 * cmajor/filters.cmajor (onepole, kthreefive lowpass, moog_ladder lowpass4)
 * with nonLinearity disabled (Drive = 0). */
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "engine.c"

#define TEST_PI 3.14159265358979323846
static int32_t pcm[2 * APP_BLOCK];
static uint32_t packet(int status, int d1, int d2)
{
    return ((uint32_t)(status & 255) << 8) | ((uint32_t)(d1 & 127) << 16) |
           ((uint32_t)(d2 & 127) << 24);
}
static void render_ticks(int n)
{
    for (int i = 0; i < n; i++) {
        engine_render(pcm, TICK, 4096);
        for (int j = 0; j < 2 * TICK; j += 2) {
            assert(pcm[j] == pcm[j + 1] && abs(pcm[j]) <= 8388607);
            assert(isfinite((float)pcm[j]));
        }
    }
}
/* ---- Independent Cmajor reference (linear, nonLinear = false) ---- */
typedef struct {
    float z;
} RefOne;
static float ref_onepole_lp(RefOne *s, float x, float G)
{
    float vn = (x - s->z) * G;
    float lp = vn + s->z;
    s->z = vn + lp;
    return lp;
}
typedef struct {
    RefOne lp1, lp2, hpf1;
    float G, K, a0, bh, bl;
} RefK35;
typedef struct {
    RefOne lp1, lp2, lp3, lp4;
    float G, K, a0, b1, b2, b3, b4;
} RefLadder;
static void ref_k35_setup(RefK35 *r, float fc, float res)
{
    double q = 1.0 + 9.0 * res;
    if (q < 1.0)
        q = 1.0;
    if (q > 10.0)
        q = 10.0;
    r->K = (float)((2.0 - 0.01) * (q - 1.0) / (10.0 - 1.0) + 0.01);
    double pi = 3.14159265358979323846;
    double wd = 2.0 * pi * fc, T = 1.0 / (double)FS;
    double wa = (2.0 / T) * tan(wd * T / 2.0);
    float g = (float)(wa * T / 2.0);
    r->G = (float)((double)g / (1.0 + (double)g));
    r->a0 = (float)(1.0 / (1.0 - r->K * r->G + r->K * r->G * r->G));
    r->bl = (float)((r->K - r->K * r->G) / (1.0f + g));
    r->bh = (float)(-1.0f / (1.0f + g));
    r->lp1.z = r->lp2.z = r->hpf1.z = 0.f;
}
static float ref_k35_process(RefK35 *r, float x)
{
    float y1 = ref_onepole_lp(&r->lp1, x, r->G);
    float S35 = r->bh * r->hpf1.z + r->bl * r->lp2.z;
    float u = r->a0 * (y1 + S35);
    float lp2 = ref_onepole_lp(&r->lp2, u, r->G);
    float y = r->K * lp2;
    /* HPF1 process; its output is discarded, state is updated. */
    float vn = (y - r->hpf1.z) * r->G;
    float lp = vn + r->hpf1.z;
    r->hpf1.z = vn + lp;
    if (r->K > 0.f)
        y *= 1.f / r->K;
    return y;
}
static void ref_ladder_setup(RefLadder *r, float fc, float res)
{
    double q = 1.0 + 9.0 * res;
    if (q < 1.0)
        q = 1.0;
    if (q > 10.0)
        q = 10.0;
    r->K = (float)(4.0 * (q - 1.0) / (10.0 - 1.0));
    double pi = 3.14159265358979323846;
    double wd = 2.0 * pi * fc, T = 1.0 / (double)FS;
    double wa = (2.0 / T) * tan(wd * T / 2.0);
    float g = (float)(wa * T / 2.0);
    float G = (float)((double)g / (1.0 + (double)g));
    r->G = G;
    r->b1 = (float)(G * G * G / (1.0f + g));
    r->b2 = (float)(G * G / (1.0f + g));
    r->b3 = (float)(G / (1.0f + g));
    r->b4 = (float)(1.0f / (1.0f + g));
    r->a0 = (float)(1.0 / (1.0 + (double)r->K * G * G * G * G));
    r->lp1.z = r->lp2.z = r->lp3.z = r->lp4.z = 0.f;
}
static float ref_ladder_process(RefLadder *r, float x)
{
    float sigma = r->b1 * r->lp1.z + r->b2 * r->lp2.z + r->b3 * r->lp3.z + r->b4 * r->lp4.z;
    float u = (x - r->K * sigma) * r->a0;
    float y = ref_onepole_lp(&r->lp1, u, r->G);
    y = ref_onepole_lp(&r->lp2, y, r->G);
    y = ref_onepole_lp(&r->lp3, y, r->G);
    y = ref_onepole_lp(&r->lp4, y, r->G);
    return y * 1.25f;
}

/* ---- Direct filter harness ---- */
static float u_from_hz(float fc)
{
    return logf(fc / FILTER_FC_MIN) / logf(FILTER_FC_MAX / FILTER_FC_MIN);
}
static float hz_from_G(float G)
{
    if (G <= 0.f)
        return 0.f;
    if (G >= 1.f)
        return 1e9f;
    float g = G / (1.f - G);
    return atanf(g) * (float)FS / (float)TEST_PI;
}
static void test_reference_and_slopes(void)
{
    filter_tables_init();
    static const float cuts[] = {500.f, 2000.f, 8000.f};
    static const float ratios[] = {0.25f, 0.5f, 1.f, 2.f, 4.f};
    const int N = 8192;
    const float step = (float)FS / N;
    float max_db = 0.f;
    for (int mode = FILTER_K35_MODE; mode <= FILTER_LADDER_MODE; mode++) {
        for (unsigned c = 0; c < sizeof cuts / sizeof *cuts; c++) {
            float fc = cuts[c];
            float res = 0.35f; /* moderate resonance, Cmajor mapping exact */
            float u = u_from_hz(fc);
            for (unsigned ri = 0; ri < sizeof ratios / sizeof *ratios; ri++) {
                float want = fc * ratios[ri];
                if (want < 80.f || want > 16000.f)
                    continue;
                float freq = roundf(want / step) * step;
                RefK35 rk;
                RefLadder rl;
                if (mode == FILTER_K35_MODE)
                    ref_k35_setup(&rk, fc, res);
                else
                    ref_ladder_setup(&rl, fc, res);
                Filter f;
                memset(&f, 0, sizeof f);
                filter_start(&f, mode);
                double sx = 0, sy = 0, ry = 0;
                int settle = N;
                for (int n = 0; n < settle + N; n++) {
                    if ((n & (TICK - 1)) == 0)
                        filter_tick(&f, mode, u, res, 0.f, 0.f);
                    double ph = 2.0 * TEST_PI * (double)freq * (double)n / (double)FS;
                    float x = 0.25f * (float)sin(ph);
                    float y = filter_sample(&f, x);
                    float yr;
                    if (mode == FILTER_K35_MODE)
                        yr = ref_k35_process(&rk, x);
                    else
                        yr = ref_ladder_process(&rl, x);
                    if (n >= settle) {
                        sx += (double)x * x;
                        sy += (double)y * y;
                        ry += (double)yr * yr;
                    }
                }
                float g_got = (float)sqrt(sy / sx);
                float g_ref = (float)sqrt(ry / sx);
                float db = 20.f * log10f(g_got / g_ref);
                if (fabsf(db) > max_db)
                    max_db = fabsf(db);
                if (fabsf(db) > 0.5f)
                    printf("    mismatch mode %d fc %.0f ratio %.2f freq %.1f db %.3f got %.5f ref %.5f\n",
                           mode, fc, ratios[ri], freq, db, g_got, g_ref);
                assert(fabsf(db) <= 0.5f);
            }
        }
        /* Slopes at resonance 0: 12 dB/oct for K35, 24 dB/oct for Ladder. */
        float fc = 200.f, u = u_from_hz(fc);
        float g2, g4;
        {
            float freq1 = roundf(1600.f / step) * step, freq2 = roundf(3200.f / step) * step;
            double sx1 = 0, sx2 = 0, s1 = 0, s2 = 0;
            for (int freq = 0; freq < 2; freq++) {
                Filter f;
                memset(&f, 0, sizeof f);
                filter_start(&f, mode);
                float fr = freq ? freq2 : freq1;
                for (int n = 0; n < 2 * N; n++) {
                    if ((n & (TICK - 1)) == 0)
                        filter_tick(&f, mode, u, 0.f, 0.f, 0.f);
                    double ph = 2.0 * TEST_PI * (double)fr * (double)n / (double)FS;
                    float x = 0.25f * (float)sin(ph);
                    float y = filter_sample(&f, x);
                    if (n >= N) {
                        if (!freq) {
                            sx1 += (double)x * x;
                            s1 += (double)y * y;
                        } else {
                            sx2 += (double)x * x;
                            s2 += (double)y * y;
                        }
                    }
                }
            }
            g2 = (float)sqrt(s1 / sx1);
            g4 = (float)sqrt(s2 / sx2);
        }
        float slope = 20.f * log10f(g4 / g2);
        printf("  %s slope %.2f dB/oct, max reference error %.3f dB\n",
               mode == FILTER_K35_MODE ? "K35" : "Ladder", slope, max_db);
        if (mode == FILTER_K35_MODE)
            assert(slope < -10.8f && slope > -13.2f);
        else
            assert(slope < -22.f && slope > -26.f);
    }
}

/* ---- Engine helpers ---- */
static void simple_patch(Patch *p)
{
    patch_defaults(p);
    p->v[INDEX][0] = 0;
    p->v[MIX][0] = 100;
    p->v[RATIO][0] = 3;
    p->v[PM_SRC][0] = NONE;
    p->v[PD_SRC][0] = NONE;
    for (int k = 0; k < 4; k++) {
        p->v[ATTACK][k] = 0;
        p->v[DECAY][k] = 0;
        p->v[SUSTAIN][k] = 100;
        p->v[RELEASE][k] = 0;
        p->v[MIX][k] = k == 0 ? 100 : 0;
    }
    p->g[FILTER_ON] = 1;
    p->g[FILTER_MODEL] = FILTER_K35;
    p->g[CUTOFF] = 50;
    p->g[RESONANCE] = 30;
    p->g[DRIVE] = 0;
}
static float voice_cutoff_hz(int v)
{
    return hz_from_G(syn.v[v].filter.c[0]);
}
static void test_bypass_and_voices(void)
{
    /* Filter off: any filter setting leaves PCM v1 identical. */
    Patch base, p;
    factory(&base, 0);
    base.g[FILTER_ON] = 0;
    engine_init(&base);
    engine_midi(packet(0x90, 60, 100));
    uint64_t h0 = 1469598103934665603ull;
    for (int t = 0; t < 40; t++) {
        engine_render(pcm, TICK, 4096);
        for (int j = 0; j < 2 * TICK; j += 2)
            h0 = (h0 ^ (uint32_t)pcm[j]) * 1099511628211ull;
    }
    p = base;
    p.g[FILTER_ON] = 0;
    p.g[FILTER_MODEL] = FILTER_LADDER;
    p.g[CUTOFF] = 0;
    p.g[RESONANCE] = 100;
    p.g[DRIVE] = 100;
    p.g[CUT1_SRC] = KEY;
    p.g[CUT1_DEPTH] = 100;
    engine_init(&p);
    engine_midi(packet(0x90, 60, 100));
    uint64_t h1 = 1469598103934665603ull;
    for (int t = 0; t < 40; t++) {
        engine_render(pcm, TICK, 4096);
        for (int j = 0; j < 2 * TICK; j += 2)
            h1 = (h1 ^ (uint32_t)pcm[j]) * 1099511628211ull;
    }
    assert(h0 == h1);

    /* KEY tracks exactly one octave per octave (depth 100 %), independent of
       bend and ratio. */
    Patch k;
    simple_patch(&k);
    k.g[CUTOFF] = 50;
    k.g[CUT1_SRC] = KEY;
    k.g[CUT1_DEPTH] = 100;
    engine_init(&k);
    engine_midi(packet(0x90, 60, 100));
    render_ticks(1);
    float f60 = voice_cutoff_hz(0);
    Patch k72 = k;
    engine_init(&k72);
    engine_midi(packet(0x90, 72, 100));
    render_ticks(1);
    float f72 = voice_cutoff_hz(0);
    printf("  KEY cutoff %.2f Hz (C4) -> %.2f Hz (C5), ratio %.4f\n", f60, f72, f72 / f60);
    assert(fabsf(f72 / f60 - 2.f) < 0.015f);
    Patch kb = k72;
    kb.g[BEND_RANGE] = 12;
    kb.g[BEND_TARGETS] = 15;
    engine_init(&kb);
    engine_midi(packet(0xE0, 127, 127));
    engine_midi(packet(0x90, 72, 100));
    render_ticks(80);
    assert(fabsf(voice_cutoff_hz(0) / f72 - 1.f) < 0.002f);
    Patch kr = k72;
    kr.v[RATIO][0] = 11;
    engine_init(&kr);
    engine_midi(packet(0x90, 72, 100));
    render_ticks(1);
    assert(fabsf(voice_cutoff_hz(0) / f72 - 1.f) < 0.002f);

    /* KEY stays 1:1 beyond MIDI 108 and below 12: the cutoff offset is the
       unclipped semitone shift; only the final summed cutoff is bounded. */
    Patch khi = k;
    khi.g[CUTOFF] = 10;
    float fbase10 = 50.f * powf(360.f, .1f);
    engine_init(&khi);
    engine_midi(packet(0x90, 120, 100));
    render_ticks(1);
    float f120 = voice_cutoff_hz(0);
    printf("  KEY MIDI 120 cutoff %.2f Hz, ratio %.3f (expect 32)\n", f120, f120 / fbase10);
    assert(fabsf(f120 / (fbase10 * 32.f) - 1.f) < 0.015f);
    Patch klo = k;
    klo.g[CUTOFF] = 90;
    float fbase90 = 50.f * powf(360.f, .9f);
    engine_init(&klo);
    engine_midi(packet(0x90, 0, 100));
    render_ticks(1);
    float f0 = voice_cutoff_hz(0);
    printf("  KEY MIDI 0 cutoff %.2f Hz, ratio %.4f (expect 0.03125)\n", f0, f0 / fbase90);
    assert(fabsf(f0 / fbase90 - 1.f / 32.f) < 0.0015f);
    /* A second source compensates the extreme KEY contribution before the
       final bound (X1 100 % adds/removes 4 octaves). */
    static const uint8_t map[4] = BANK_CC_DEFAULT;
    Patch kcomp = k;
    kcomp.g[CUTOFF] = 50;
    kcomp.g[CUT1_SRC] = KEY;
    kcomp.g[CUT1_DEPTH] = 100;
    kcomp.g[CUT2_SRC] = X1;
    kcomp.g[CUT2_DEPTH] = -100;
    engine_init(&kcomp);
    engine_cc_map(map);
    engine_midi(packet(0xB0, 1, 127));
    render_ticks(150);
    engine_midi(packet(0x90, 120, 100));
    render_ticks(1);
    assert(fabsf(voice_cutoff_hz(0) / (f60 * 2.f) - 1.f) < 0.02f);
    kcomp.g[CUT2_DEPTH] = 100;
    engine_init(&kcomp);
    engine_cc_map(map);
    engine_midi(packet(0xB0, 1, 127));
    render_ticks(150);
    engine_midi(packet(0x90, 0, 100));
    render_ticks(1);
    assert(fabsf(voice_cutoff_hz(0) / (f60 * .5f) - 1.f) < 0.02f);

    /* One unipolar source reaches four octaves at full scale; VEL too. */
    Patch x1 = k;
    x1.g[CUT1_SRC] = X1;
    x1.g[CUT1_DEPTH] = 100;
    engine_init(&x1);
    engine_cc_map(map);
    engine_midi(packet(0xB0, 1, 127));
    render_ticks(150);
    engine_midi(packet(0x90, 60, 100));
    render_ticks(1);
    float fx = voice_cutoff_hz(0);
    printf("  X1 full-scale cutoff %.2f Hz, factor %.3f\n", fx, fx / f60);
    assert(fabsf(fx / f60 - 16.f) < 0.3f);

    /* Four signed cutoff routes add before clamping, independently. */
    Patch q;
    simple_patch(&q);
    q.g[CUTOFF] = 50;
    static const int srcs[4] = {X1, X2, X3, X4};
    static const int depths[4] = {50, -25, 75, -50};
    static const int ccs[4] = {1, 2, 11, 64};
    static const int vals[4] = {127, 64, 32, 96};
    for (int i = 0; i < 4; i++) {
        q.g[CUT1_SRC + i] = (int8_t)srcs[i];
        q.g[CUT1_DEPTH + i] = (int8_t)depths[i];
    }
    engine_init(&q);
    engine_cc_map(map);
    for (int i = 0; i < 4; i++)
        engine_midi(packet(0xB0, ccs[i], vals[i]));
    render_ticks(150);
    engine_midi(packet(0x90, 60, 100));
    render_ticks(1);
    float oct = 0.f;
    for (int i = 0; i < 4; i++)
        oct += (depths[i] * .01f) * ((float)vals[i] / 127.f) * 4.f;
    float expect = f60 * powf(2.f, oct);
    float got = voice_cutoff_hz(0);
    printf("  4 routes oct %.3f expected %.1f Hz got %.1f Hz\n", oct, expect, got);
    assert(fabsf(got / expect - 1.f) < 0.02f);
    /* Removing one route changes only its own contribution. */
    Patch q3 = q;
    q3.g[CUT3_SRC] = NONE;
    engine_init(&q3);
    engine_cc_map(map);
    for (int i = 0; i < 4; i++)
        engine_midi(packet(0xB0, ccs[i], vals[i]));
    render_ticks(150);
    engine_midi(packet(0x90, 60, 100));
    render_ticks(1);
    float expect3 = f60 * powf(2.f, oct - (depths[2] * .01f) * ((float)vals[2] / 127.f) * 4.f);
    assert(fabsf(voice_cutoff_hz(0) / expect3 - 1.f) < 0.02f);
    /* Extreme sums clamp to 50 Hz and 18 kHz. */
    Patch qc = q;
    for (int i = 0; i < 4; i++) {
        qc.g[CUT1_SRC + i] = (int8_t)srcs[i];
        qc.g[CUT1_DEPTH + i] = 100;
    }
    engine_init(&qc);
    engine_cc_map(map);
    for (int i = 0; i < 4; i++)
        engine_midi(packet(0xB0, ccs[i], 127));
    render_ticks(150);
    engine_midi(packet(0x90, 60, 100));
    render_ticks(1);
    assert(fabsf(voice_cutoff_hz(0) - FILTER_FC_MAX) / FILTER_FC_MAX < 0.02f);
    qc.g[CUTOFF] = 0;
    for (int i = 0; i < 4; i++)
        qc.g[CUT1_DEPTH + i] = -100;
    engine_init(&qc);
    engine_cc_map(map);
    for (int i = 0; i < 4; i++)
        engine_midi(packet(0xB0, ccs[i], 127));
    render_ticks(150);
    engine_midi(packet(0x90, 60, 100));
    render_ticks(1);
    assert(fabsf(voice_cutoff_hz(0) - FILTER_FC_MIN) / FILTER_FC_MIN < 0.02f);

    /* Fast envelope is not slowed by the control smoothing. */
    Patch e;
    simple_patch(&e);
    e.g[CUTOFF] = 20;
    e.g[CUT1_SRC] = E1;
    e.g[CUT1_DEPTH] = 100;
    e.v[ATTACK][0] = 0;
    engine_init(&e);
    engine_midi(packet(0x90, 60, 100));
    render_ticks(6);
    float fbase = 50.f * powf(360.f, .2f);
    float fe = voice_cutoff_hz(0);
    printf("  E1 fast attack cutoff %.1f Hz, ratio to base %.2f\n", fe, fe / fbase);
    assert(fe / fbase > 12.f);

    /* Source change passes through zero depth before rising. */
    Patch r = k;
    r.g[CUT1_SRC] = X1;
    r.g[CUT1_DEPTH] = 100;
    engine_init(&r);
    engine_cc_map(map);
    engine_midi(packet(0xB0, 1, 127));
    engine_midi(packet(0xB0, 2, 127));
    render_ticks(150);
    engine_midi(packet(0x90, 60, 100));
    render_ticks(2);
    Patch r2 = r;
    r2.g[CUT1_SRC] = X2;
    engine_set(&r2);
    render_ticks(1);
    assert(syn.f_src[0] == X1);
    float prev = syn.f_depth[0];
    int guard = 0;
    while (syn.f_src[0] != X2 && guard++ < 60) {
        render_ticks(1);
        if (syn.f_src[0] != X2)
            assert(fabsf(syn.f_depth[0]) <= fabsf(prev) + 1e-6f);
        prev = syn.f_depth[0];
    }
    assert(syn.f_src[0] == X2);
    render_ticks(80);
    assert(fabsf(syn.f_depth[0] - 1.f) < 1e-3f);

    /* VEL is unipolar and reaches four octaves; L1 is bipolar, swinging both
       sides of the base cutoff. */
    Patch vel = e;
    vel.g[CUTOFF] = 30;
    vel.g[CUT1_SRC] = VEL;
    vel.g[CUT1_DEPTH] = 100;
    engine_init(&vel);
    engine_midi(packet(0x90, 60, 32));
    render_ticks(1);
    float fv32 = voice_cutoff_hz(0);
    float fbase30 = 50.f * powf(360.f, .3f);
    assert(fabsf(fv32 / (fbase30 * powf(2.f, 4.f * 32.f / 127.f)) - 1.f) < 0.02f);
    engine_init(&vel);
    engine_midi(packet(0x90, 60, 127));
    render_ticks(1);
    assert(fabsf(voice_cutoff_hz(0) / (fbase30 * 16.f) - 1.f) < 0.02f);

    Patch l1;
    simple_patch(&l1);
    l1.g[CUTOFF] = 70;
    l1.g[CUT1_SRC] = L1;
    l1.g[CUT1_DEPTH] = 100;
    l1.v[SHAPE][0] = 1; /* triangle -1..+1 */
    l1.v[RATE][0] = 100;
    l1.v[RESET][0] = 1;
    engine_init(&l1);
    float fbase70 = 50.f * powf(360.f, .7f);
    engine_midi(packet(0x90, 60, 100));
    render_ticks(1);
    float flo = voice_cutoff_hz(0);
    assert(flo < fbase70);
    render_ticks(16);
    float fhi = voice_cutoff_hz(0);
    assert(fhi > fbase70);

    /* Base cutoff ramps from the current value (95 % in 21 ticks, 15.24 ms)
       and reverses without jumping. */
    Patch ramp;
    simple_patch(&ramp);
    ramp.g[CUTOFF] = 20;
    engine_init(&ramp);
    engine_midi(packet(0x90, 60, 100));
    render_ticks(4);
    float start = syn.f_cutoff;
    assert(fabsf(start - .2f) < 1e-6f);
    ramp.g[CUTOFF] = 80;
    engine_set(&ramp);
    render_ticks(1);
    assert(fabsf(syn.f_cutoff - (start + (.8f - start) * .135f)) < 1e-6f);
    int ramp_ticks = 1;
    while (syn.f_cutoff < .8f - .05f * (.8f - start) && ramp_ticks < 64) {
        render_ticks(1);
        ramp_ticks++;
    }
    assert(ramp_ticks == 21);
    float before_rev = syn.f_cutoff;
    ramp.g[CUTOFF] = 10;
    engine_set(&ramp);
    render_ticks(1);
    assert(syn.f_cutoff < before_rev &&
           fabsf(syn.f_cutoff - (before_rev + (.1f - before_rev) * .135f)) < 1e-6f);

    /* Independent voices: two notes keep separate filter states and cutoffs,
       and the summed bus equals the sum of the isolated voices in the linear
       range. */
    Patch v;
    simple_patch(&v);
    v.g[CUTOFF] = 45;
    v.g[RESONANCE] = 25;
    v.g[CUT1_SRC] = KEY;
    v.g[CUT1_DEPTH] = 100;
    v.v[MIX][0] = 20;
    int32_t *sa = malloc(sizeof(int32_t) * 2 * TICK * 40);
    int32_t *sb = malloc(sizeof(int32_t) * 2 * TICK * 40);
    int32_t *sab = malloc(sizeof(int32_t) * 2 * TICK * 40);
    assert(sa && sb && sab);
    engine_init(&v);
    engine_midi(packet(0x90, 48, 100));
    for (int t = 0; t < 8; t++) {
        engine_render(sab, TICK, 512);
        memcpy(sa + t * 2 * TICK, sab, sizeof(int32_t) * 2 * TICK);
    }
    float fa = voice_cutoff_hz(0);
    int va = 0;
    while (!syn.v[va].active)
        va++;
    int va_idx = va;
    engine_init(&v);
    engine_midi(packet(0x90, 72, 100));
    for (int t = 0; t < 8; t++) {
        engine_render(sab, TICK, 512);
        memcpy(sb + t * 2 * TICK, sab, sizeof(int32_t) * 2 * TICK);
    }
    float fb = voice_cutoff_hz(0);
    int vb_idx = 0;
    while (!syn.v[vb_idx].active)
        vb_idx++;
    engine_init(&v);
    engine_midi(packet(0x90, 48, 100));
    engine_midi(packet(0x90, 72, 100));
    for (int t = 0; t < 8; t++) {
        engine_render(pcm, TICK, 512);
        for (int j = 0; j < 2 * TICK; j++) {
            int32_t sum = sa[t * 2 * TICK + j] + sb[t * 2 * TICK + j];
            assert(abs(pcm[j] - sum) <= 4);
        }
    }
    float fv0 = 0, fv1 = 0;
    int found = 0;
    for (int i = 0; i < VOICES; i++)
        if (syn.v[i].active) {
            if (!found)
                fv0 = voice_cutoff_hz(i);
            else
                fv1 = voice_cutoff_hz(i);
            found++;
        }
    assert(found == 2);
    (void)va_idx;
    (void)vb_idx;
    assert(fabsf(fa / fv0 - 1.f) < 0.01f || fabsf(fa / fv1 - 1.f) < 0.01f);
    assert(fabsf(fb / fv0 - 1.f) < 0.01f || fabsf(fb / fv1 - 1.f) < 0.01f);
    assert(fabsf(fv0 - fv1) > 1.f);
    free(sa);
    free(sb);
    free(sab);
}

static void test_transition_and_tail(void)
{
    /* Model change goes through dry and resets the new model state. */
    filter_tables_init();
    float u = u_from_hz(1000.f), res = .2f;
    Filter f;
    memset(&f, 0, sizeof f);
    filter_start(&f, FILTER_K35_MODE);
    filter_tick(&f, FILTER_K35_MODE, u, res, 0.f, 0.f);
    for (int n = 0; n < 64; n++)
        (void)filter_sample(&f, 0.3f);
    assert(fm_fabsf(f.z[0]) + fm_fabsf(f.z[1]) + fm_fabsf(f.z[2]) > 1e-4f);
    float prev = 0.3f, maxstep = 0.f;
    Filter g = f;
    /* Charge only the K35 state; switch and feed zero: Ladder must stay at 0. */
    for (int n = 0; n < 12 * TICK; n++) {
        if ((n & (TICK - 1)) == 0)
            filter_tick(&g, FILTER_LADDER_MODE, u, res, 0.f, 0.f);
        float y = filter_sample(&g, 0.f);
        assert(isfinite(y));
        if (n > 2 * TICK && g.mode == FILTER_LADDER_MODE) {
            assert(g.z[0] == 0.f && g.z[1] == 0.f && g.z[2] == 0.f && g.z[3] == 0.f);
        }
    }
    assert(g.mode == FILTER_LADDER_MODE);
    /* Constant dry input: the crossfade itself must be continuous. */
    memset(&f, 0, sizeof f);
    filter_start(&f, FILTER_K35_MODE);
    filter_tick(&f, FILTER_K35_MODE, u, res, 0.f, 0.f);
    prev = 0.f;
    int switched = 0;
    for (int n = 0; n < 20 * TICK; n++) {
        if ((n & (TICK - 1)) == 0)
            filter_tick(&f, FILTER_LADDER_MODE, u, res, 0.f, 0.f);
        float y = filter_sample(&f, 0.25f);
        assert(isfinite(y));
        if (f.mode == FILTER_LADDER_MODE)
            switched = 1;
        if (n > 2 * TICK) {
            float d = fabsf(y - prev);
            if (d > maxstep)
                maxstep = d;
        }
        prev = y;
    }
    assert(switched && maxstep < 0.02f);
    printf("  model switch max sample step %.5f\n", maxstep);

    /* Engine-level model switch: fade out K35, then fade in Ladder. */
    Patch p;
    simple_patch(&p);
    p.g[RESONANCE] = 60;
    p.g[DRIVE] = 40;
    engine_init(&p);
    engine_midi(packet(0x90, 60, 100));
    render_ticks(40);
    assert(syn.v[0].filter.mode == FILTER_K35_MODE);
    Patch l = p;
    l.g[FILTER_MODEL] = FILTER_LADDER;
    engine_set(&l);
    render_ticks(1);
    assert(syn.v[0].filter.mode == FILTER_K35_MODE);
    assert(syn.v[0].filter.phase == FILTER_OUT);
    render_ticks(4);
    assert(syn.v[0].filter.mode == FILTER_K35_MODE || syn.v[0].filter.mode == FILTER_LADDER_MODE);
    render_ticks(16);
    assert(syn.v[0].filter.mode == FILTER_LADDER_MODE);
    assert(syn.v[0].filter.fade == 1.f);

    /* Resonance tail after note-off is kept, then the voice is freed within
       the bounded duration, and output eventually falls silent. */
    for (int model = 0; model < 2; model++) {
        Patch t;
        simple_patch(&t);
        t.g[FILTER_MODEL] = (int8_t)model;
        t.g[CUTOFF] = 50;
        t.g[RESONANCE] = 75;
        t.g[DRIVE] = 30;
        engine_init(&t);
        engine_midi(packet(0x90, 60, 100));
        render_ticks(80);
        engine_midi(packet(0x80, 60, 0));
        int ticks = 0;
        int64_t energy = 0;
        while (engine_count() && ticks < FILTER_TAIL_MAX_TICKS + 200) {
            engine_render(pcm, TICK, 4096);
            for (int j = 0; j < 2 * TICK; j += 2)
                energy += (int64_t)pcm[j] * pcm[j];
            ticks++;
        }
        printf("  %s release tail freed after %d control ticks, energy %lld\n",
               model == FILTER_K35 ? "K35" : "Ladder", ticks, (long long)energy);
        assert(energy > 0);
        assert(ticks > 2);
        assert(engine_count() == 0);
        assert(ticks <= FILTER_TAIL_MAX_TICKS + 10);
        render_ticks(300);
        int64_t last = 0;
        for (int k = 0; k < 20; k++) {
            engine_render(pcm, TICK, 4096);
            for (int j = 0; j < 2 * TICK; j += 2)
                last += (int64_t)pcm[j] * pcm[j];
        }
        printf("    residual energy %lld\n", (long long)last);
        assert(last < 100);
    }

    /* Voice stealing clears the new note's filter state; tail stays dry. */
    Patch s;
    simple_patch(&s);
    s.g[RESONANCE] = 80;
    engine_init(&s);
    engine_midi(packet(0x90, 60, 100));
    render_ticks(30);
    for (int i = 0; i < 4; i++)
        engine_midi(packet(0x90, 60 + i * 2, 100));
    render_ticks(20);
    int victim = -1;
    for (int i = 0; i < VOICES; i++)
        if (syn.v[i].active && syn.v[i].filter.mode) {
            victim = i;
            break;
        }
    assert(victim >= 0);
    int old_id = syn.v[victim].id;
    float oldtail = syn.v[victim].last;
    (void)oldtail;
    /* Force a steal on that slot by filling voices then sending a new note. */
    engine_note(old_id + 100, 72, 100);
    /* Find newly initialised voice (age highest) and verify filter cleared. */
    int nv = 0;
    for (int i = 1; i < VOICES; i++)
        if (syn.v[i].age > syn.v[nv].age)
            nv = i;
    assert(syn.v[nv].filter.z[0] == 0.f && syn.v[nv].filter.z[1] == 0.f &&
           syn.v[nv].filter.z[2] == 0.f && syn.v[nv].filter.z[3] == 0.f);
    assert(syn.v[nv].filter.mode == FILTER_K35_MODE);
}

static void test_drive_and_extremes(void)
{
    filter_tables_init();
    /* Drive: continuous at zero, non-linear and bounded at full scale. */
    for (int mode = FILTER_K35_MODE; mode <= FILTER_LADDER_MODE; mode++) {
        float fc = 1000.f, u = u_from_hz(fc), res = .1f;
        float out0[2048], out1[2048], out01[2048];
        double rms[3] = {0};
        float *outs[3] = {out0, out01, out1};
        float drives[3] = {0.f, .01f, 1.f};
        for (int d = 0; d < 3; d++) {
            Filter f;
            memset(&f, 0, sizeof f);
            filter_start(&f, mode);
            filter_tick(&f, mode, u, res, drives[d], drives[d]);
            double sum = 0;
            for (int n = 0; n < 2048; n++) {
                if (n && (n & (TICK - 1)) == 0)
                    filter_tick(&f, mode, u, res, drives[d], drives[d]);
                double ph = 2.0 * TEST_PI * 300.0 * (double)n / (double)FS;
                float x = 1.0f * (float)sin(ph);
                float y = filter_sample(&f, x);
                assert(isfinite(y));
                outs[d][n] = y;
                sum += (double)y * y;
            }
            rms[d] = sqrt(sum / 2048);
        }
        float diff = 0.f, maxabs = 0.f;
        for (int n = 0; n < 2048; n++) {
            float d = fabsf(out01[n] - out0[n]);
            if (d > diff)
                diff = d;
            if (fabsf(out1[n]) > maxabs)
                maxabs = fabsf(out1[n]);
        }
        printf("  %s drive diff .01=%.5f, full rms %.3f (lin %.3f), max %.3f\n",
               mode == FILTER_K35_MODE ? "K35" : "Ladder", diff, rms[2], rms[0], maxabs);
        assert(diff < 0.02f);
        assert(rms[2] < rms[0] * 0.9f);
        assert(maxabs < 2.f);
    }

    /* Direct parameter ramps and reversal are continuous and finite. */
    for (int mode = FILTER_K35_MODE; mode <= FILTER_LADDER_MODE; mode++) {
        Filter f;
        memset(&f, 0, sizeof f);
        filter_start(&f, mode);
        float prev = 0.f, maxstep = 0.f;
        float u = .15f;
        int dir = 1;
        for (int t = 0; t < 300; t++) {
            if (t == 150)
                dir = -1;
            u += dir * 0.005f;
            if (u < .05f)
                u = .05f;
            if (u > .95f)
                u = .95f;
            float res = t < 100 ? .1f : t < 200 ? .9f : .4f;
            float drive = t < 120 ? 0.f : t < 220 ? 1.f : .3f;
            filter_tick(&f, mode, u, res, drive, drive);
            for (int n = 0; n < TICK; n++) {
                float y = filter_sample(&f, 0.25f);
                assert(isfinite(y));
                if (t > 1 && fabsf(y - prev) > maxstep)
                    maxstep = fabsf(y - prev);
                prev = y;
            }
        }
        assert(maxstep < 0.08f);
        printf("  %s sweep max step %.5f\n", mode == FILTER_K35_MODE ? "K35" : "Ladder", maxstep);
    }

    /* Engine extremes: both models, all four cutoff routes, drive and
       resonance maxed, rapid cutoff reversals and four voices. */
    static const uint8_t map[4] = BANK_CC_DEFAULT;
    for (int model = 0; model < 2; model++) {
        Patch p;
        simple_patch(&p);
        p.g[FILTER_MODEL] = (int8_t)model;
        p.g[RESONANCE] = 100;
        p.g[DRIVE] = 100;
        static const int srcs[4] = {E1, L1, X1, KEY};
        for (int i = 0; i < 4; i++) {
            p.g[CUT1_SRC + i] = (int8_t)srcs[i];
            p.g[CUT1_DEPTH + i] = (i & 1) ? -100 : 100;
        }
        p.v[MIX][0] = 100;
        p.v[MIX][1] = 50;
        engine_init(&p);
        engine_cc_map(map);
        for (int i = 0; i < 4; i++)
            engine_midi(packet(0xB0, (int[]){1, 2, 11, 64}[i], (i & 1) ? 127 : 0));
        for (int i = 0; i < 4; i++)
            engine_midi(packet(0x90, 36 + i * 24, 80 + i * 10));
        for (int step = 0; step < 400; step++) {
            if ((step % 7) == 0) {
                p.g[CUTOFF] = (step & 1) ? 100 : 0;
                p.g[RESONANCE] = (step % 3 == 0) ? 0 : 100;
                p.g[DRIVE] = (step % 5 == 0) ? 0 : 100;
                engine_set(&p);
            }
            if ((step % 11) == 0)
                engine_midi(packet(0xB0, (step & 1) ? 1 : 64, (step & 2) ? 127 : 0));
            render_ticks(1);
            assert(engine_count() > 0 && engine_count() <= VOICES);
        }
        for (int i = 0; i < 4; i++)
            engine_midi(packet(0x80, 36 + i * 24, 0));
        int guard = 0;
        while (engine_count() && guard++ < FILTER_TAIL_MAX_TICKS + 400)
            render_ticks(1);
        assert(engine_count() == 0);
        assert(guard <= FILTER_TAIL_MAX_TICKS + 20);
        render_ticks(300);
        int32_t last = 0;
        for (int k = 0; k < 20; k++) {
            engine_render(pcm, TICK, 4096);
            for (int j = 0; j < 2 * TICK; j += 2)
                if (abs(pcm[j]) > abs(last))
                    last = pcm[j];
        }
        printf("  %s extreme residual peak %d\n", model == 0 ? "K35" : "Ladder", last);
        assert(abs(last) < 100);
    }
}

static void fail_bound(const char *what, float v, float bound, int tick, int idx)
{
    if (!(isfinite(v) && fabsf(v) <= bound)) {
        printf("  %s unstable at tick %d[%d]: %.9g (bound %.3g)\n", what, tick, idx, v, bound);
        assert(0);
    }
}
static void test_square_high_resonance(void)
{
    /* Max resonance, Drive = 0 (no protective saturation), fast square LFO
       over 8 octaves for 3 seconds: independent coefficient interpolation
       must not break the high-resonance feedback loop. */
    const int ticks = 3 * FS / TICK;
    for (int model = 0; model < 2; model++) {
        Patch p;
        simple_patch(&p);
        p.g[FILTER_MODEL] = (int8_t)model;
        p.g[CUTOFF] = 50;
        p.g[RESONANCE] = 100;
        p.g[DRIVE] = 0;
        p.g[CUT1_SRC] = L1;
        p.g[CUT1_DEPTH] = 100;
        p.v[SHAPE][0] = 3; /* square -1/+1: 8 octaves peak to peak */
        p.v[RATE][0] = 100;
        p.v[RESET][0] = 1;
        p.v[MIX][0] = 100;
        engine_init(&p);
        engine_midi(packet(0x90, 60, 127));
        float maxz = 0.f, maxlast = 0.f, maxbus = 0.f, maxdc = 0.f;
        float minG = 1.f, maxG = 0.f;
        const float ZBOUND = 8.f, VBOUND = 4.f, BBOUND = 8.f, DCBOUND = 4.f;
        for (int t = 0; t < ticks; t++) {
            engine_render(pcm, TICK, 4096);
            for (int j = 0; j < 2 * TICK; j += 2)
                assert(abs(pcm[j]) <= 8388607);
            float G = syn.v[0].filter.c[0];
            if (G < minG)
                minG = G;
            if (G > maxG)
                maxG = G;
            for (int v = 0; v < VOICES; v++) {
                if (!syn.v[v].active)
                    continue;
                for (int k = 0; k < 4; k++) {
                    float z = syn.v[v].filter.z[k];
                    fail_bound("filter state", z, ZBOUND, t, k);
                    if (fabsf(z) > maxz)
                        maxz = fabsf(z);
                }
                fail_bound("voice output", syn.v[v].last, VBOUND, t, v);
                if (fabsf(syn.v[v].last) > maxlast)
                    maxlast = fabsf(syn.v[v].last);
            }
            for (int j = 0; j < TICK; j++) {
                fail_bound("internal bus", host_bus[j], BBOUND, t, j);
                if (fabsf(host_bus[j]) > maxbus)
                    maxbus = fabsf(host_bus[j]);
            }
            fail_bound("dc bus", syn.dc, DCBOUND, t, 0);
            if (fabsf(syn.dc) > maxdc)
                maxdc = fabsf(syn.dc);
        }
        printf("  %s square LFO: max|z| %.3f, |voice| %.3f, |bus| %.3f, |dc| %.3f, G %.4f..%.4f\n",
               model == FILTER_K35 ? "K35" : "Ladder", maxz, maxlast, maxbus, maxdc, minG, maxG);
        assert(maxG - minG > 0.4f);
        /* Release: fast envelope, ring dies within the bounded tail, then
           internal bus and PCM return to exact silence. */
        engine_midi(packet(0x80, 60, 0));
        int guard = 0;
        while (engine_count() && guard++ < FILTER_TAIL_MAX_TICKS + 200) {
            engine_render(pcm, TICK, 4096);
            for (int v = 0; v < VOICES; v++)
                if (syn.v[v].active)
                    for (int k = 0; k < 4; k++)
                        fail_bound("release state", syn.v[v].filter.z[k], ZBOUND, guard, k);
            for (int j = 0; j < TICK; j++)
                fail_bound("release bus", host_bus[j], BBOUND, guard, j);
        }
        assert(engine_count() == 0 && guard <= FILTER_TAIL_MAX_TICKS + 20);
        render_ticks(300);
        for (int t = 0; t < 20; t++) {
            engine_render(pcm, TICK, 4096);
            for (int j = 0; j < TICK; j++) {
                assert(host_bus[j] == 0.f);
                assert(pcm[2 * j] == 0 && pcm[2 * j + 1] == 0);
            }
            for (int k = 0; k < 4; k++)
                assert(syn.v[0].filter.z[k] == 0.f);
        }
    }
}

int main(void)
{
    filter_tables_init();
    printf("Reference and slopes:\n");
    test_reference_and_slopes();
    printf("Bypass, routing and voices:\n");
    test_bypass_and_voices();
    printf("Transition and release:\n");
    test_transition_and_tail();
    printf("Drive, sweeps and extremes:\n");
    test_drive_and_extremes();
    printf("Square LFO, max resonance, Drive 0:\n");
    test_square_high_resonance();
    printf("OK. Filter table %zu B, voice %zu B\n",
           sizeof filter_g_table, sizeof(Voice));
    return 0;
}
