/* PRISME 03 lot 12 — production v3 modulation route DSP tests (Ratio, Fine, Level).
 *
 * Links directly against prisme/engine.c (single source of truth for DSP).
 * Run via `make test` target `routes` (both FM1B_CPU2=1 and 1-core builds):
 *   cc -std=c99 -DPLAT_HOST -DFM1B_CPU2=1 -O2 -ffp-contract=off -Wall -Wextra -Werror \
 *      -Iprisme -I.upstream/fm1-base/include tests/routes.c -lm -o <out>
 */
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "engine.c"

#if FM1B_CPU2
/* Host stand-in for the second core (same model as tests/play.c). Can corrupt
 * worker route state too, to prove fallback restores it from committed voices. */
static int c2_on = 1, c2_accept = 1, c2_fail_wait = 0, c2_corrupt = 0;
static int c2_runs = 0, c2_waits = 0;
int plat_cpu2_set(int on)
{
    c2_on = on;
    return 0;
}
int plat_cpu2_on(void)
{
    return c2_on;
}
int plat_cpu2_run(void (*fn)(uint32_t), uint32_t arg)
{
    c2_runs++;
    if (!c2_accept)
        return 0;
    fn(arg);
    if (c2_corrupt) {
        work[0].op[0].phase = .371f;
        work[0].history[0] = 7.f;
        work[0].rsrc[MSRC_RATIO][0] = X4;
        work[0].rcur[MSRC_RATIO][0] = -21.5f;
        work[0].rcur[MSRC_LEVEL][1] = 0.8f;
        work[1].active = 0;
        aux[0] = 3.f;
        aux_r[TICK - 1] = -4.f;
    }
    return 1;
}
int plat_cpu2_wait(void)
{
    c2_waits++;
    return c2_fail_wait ? -1 : 0;
}
#endif

_Static_assert(sizeof(PatchV3) == 137 && offsetof(PatchV3, msrc) == 97 && offsetof(PatchV3, mdepth) == 109 &&
               offsetof(PatchV3, fx) == 121, "P2.1 keeps exact 137-byte v3 patch prefix");
_Static_assert(sizeof(PatchV4) == 154 && offsetof(PatchV4, msrc) == 97 && offsetof(PatchV4, mdepth) == 109 &&
               offsetof(PatchV4, fx) == 121, "PatchV4 keeps v3 msrc/mdepth/fx offsets");
_Static_assert(sizeof(BankV4) == 19956, "BankV4 RAM size");

static int32_t lr_tick[2 * TICK];
static int32_t blk_lr[256];

static void render_blocks(int32_t *dst, int blocks)
{
    for (int b = 0; b < blocks; b++) {
        engine_render(dst + b * 256, 128, 4096);
        for (int j = 0; j < 2 * 128; j++)
            assert(abs(dst[b * 256 + j]) <= 8388607);
    }
}
static void run_ticks(int n)
{
    for (int t = 0; t < n; t++) {
        engine_render(lr_tick, TICK, 4096);
        for (int j = 0; j < 2 * TICK; j++)
            assert(abs(lr_tick[j]) <= 8388607);
    }
}
static void run_blocks(int n)
{
    for (int b = 0; b < n; b++)
        engine_render(blk_lr, 128, 4096);
}
static int voice_slot_of(int id)
{
    for (int i = 0; i < VOICES; i++)
        if (syn.v[i].active && syn.v[i].id == id)
            return i;
    return -1;
}

/* Simple carrier-friendly base patch: sine on op 0, others silent, filter off. */
static void carrier_patch(PatchV3 *p, int ratio_idx)
{
    patch_v3_defaults(p);
    for (int i = 0; i < 4; i++) {
        p->v[INDEX][i] = 0;
        p->v[AMOUNT][i] = 0;
        p->v[DEPTH][i] = 0;
        p->v[PM_SRC][i] = NONE;
        p->v[PM_MOD_SRC][i] = NONE;
        p->v[PM_MOD][i] = 0;
        p->v[RATIO][i] = (int8_t)ratio_idx;
        p->v[FINE][i] = 0;
        p->v[MIX][i] = (int8_t)(i == 0 ? 100 : 0);
        p->v[ATTACK][i] = 0;
        p->v[DECAY][i] = 0;
        p->v[SUSTAIN][i] = 100;
        p->v[RELEASE][i] = 20;
    }
    p->g[FILTER_ON] = 0;
    p->g[PLAY_MODE] = PLAY_POLY;
}

static void test_neutral_pcm_bit_identical(void)
{
    static int32_t a[256 * 260], b[256 * 260];
    for (int mode = 0; mode < 6; mode++) {
        PatchV3 pv;
        Patch p2;
        if (mode < 4) {
            factory(&p2, mode);
            patch_v3_from_v2(&pv, &p2, "FACT");
        } else if (mode == 4) {
            patch_v3_defaults(&pv);
        } else {
            factory(&p2, 2); /* MIST */
            patch_v3_from_v2(&pv, &p2, "ROUTE");
            pv.g[PLAY_MODE] = PLAY_MONO;
            pv.g[FILTER_ON] = 1;
            pv.g[FILTER_MODEL] = FILTER_LADDER;
        }
        for (int r = 0; r < MSRC_ROWS; r++)
            for (int i = 0; i < 4; i++) {
                pv.msrc[r][i] = NONE;
                pv.mdepth[r][i] = (int8_t)(r == MSRC_RATIO ? 24 : (r == MSRC_FINE ? -100 : 100));
            }
        memcpy(&p2, &pv, sizeof p2);

        engine_init(&p2);
        engine_note(1, 60, 100); engine_note(2, 64, 88); engine_note(3, 67, 120); engine_note(4, 70, 75);
        engine_cc(1, 90); engine_cc(2, 60); engine_bend(11200);
        render_blocks(a, 120);
        engine_set(&p2);
        render_blocks(a + 256 * 120, 140);
        engine_stop();

        engine_init_v3(&pv);
        engine_note(1, 60, 100); engine_note(2, 64, 88); engine_note(3, 67, 120); engine_note(4, 70, 75);
        engine_cc(1, 90); engine_cc(2, 60); engine_bend(11200);
        render_blocks(b, 120);
        engine_set_v3(&pv);
        render_blocks(b + 256 * 120, 140);
        engine_stop();

        assert(memcmp(a, b, sizeof a) == 0);
    }
    printf("  neutral PCM bit-identical to v2 across 6 patches/modes (incl. non-zero OFF depths)\n");
}

static void test_ratio_and_fine_continuous(void)
{
    PatchV3 p;
    carrier_patch(&p, 3); /* RATIO index 3 = 1.00 harmonic */
    p.msrc[MSRC_RATIO][0] = X1;
    p.mdepth[MSRC_RATIO][0] = 7; /* +7 ST: continuous interval, not ratio-table snap */
    engine_init_v3(&p);
    engine_cc_map((const uint8_t[]){1, 2, 11, 64});
    engine_cc(1, 127);
    engine_note(0, 69, 100);
    run_ticks(500);
    int vs = voice_slot_of(0);
    assert(vs >= 0);
    float base_inc = syn.v[vs].hz * syn.target[0].pitch / FS;
    float ratio = syn.v[vs].op[0].inc / base_inc;
    float want7 = fm_exp2f(7.f / 12.f);
    assert(fabsf(ratio - want7) < 0.002f);
    assert(fabsf(ratio - 1.5f) > 0.0008f); /* NOT snapped to 1.50 ratio table entry */

    /* Harmonic base 1.25 with negative -19 ST. */
    p.v[RATIO][0] = 4;
    p.mdepth[MSRC_RATIO][0] = -19;
    engine_set_v3(&p);
    run_ticks(500);
    base_inc = syn.v[vs].hz * syn.target[0].pitch / FS;
    ratio = syn.v[vs].op[0].inc / base_inc;
    assert(fabsf(ratio - fm_exp2f(-19.f / 12.f)) < 0.003f);

    /* Combined Ratio + Fine in semitones (+12 ST + (-25 ct) = +11.75 ST). */
    carrier_patch(&p, 3);
    p.msrc[MSRC_RATIO][0] = X1; p.mdepth[MSRC_RATIO][0] = 12;
    p.msrc[MSRC_FINE][0] = X1;  p.mdepth[MSRC_FINE][0] = -25;
    engine_init_v3(&p);
    engine_cc(1, 127);
    engine_note(0, 69, 100);
    run_ticks(500);
    vs = voice_slot_of(0);
    base_inc = syn.v[vs].hz * syn.target[0].pitch / FS;
    ratio = syn.v[vs].op[0].inc / base_inc;
    assert(fabsf(ratio - fm_exp2f(11.75f / 12.f)) < 0.002f);

    /* OFF keeps stored depth on target while audio returns to base ratio. */
    p.msrc[MSRC_RATIO][0] = NONE;
    p.msrc[MSRC_FINE][0] = NONE;
    engine_set_v3(&p);
    run_ticks(500);
    assert(syn.rt_tdepth[MSRC_RATIO][0] == 12 && syn.rt_tdepth[MSRC_FINE][0] == -25);
    assert(fabsf(syn.v[vs].op[0].inc - base_inc) < 1e-6f);
    assert(syn.v[vs].rsrc[MSRC_RATIO][0] == NONE && syn.v[vs].rcur[MSRC_RATIO][0] == 0.f);

    /* Defensive source domain: O1 rejected on engine msrc route. */
    p.msrc[MSRC_RATIO][0] = O1;
    engine_set_v3(&p);
    assert(syn.rt_tsrc[MSRC_RATIO][0] == NONE);

    /* Frequency bounds: extreme notes/ratios/bend with both polarities never exceed (0, .45]. */
    for (int pass = 0; pass < 2; pass++) {
        carrier_patch(&p, pass ? 18 : 0); /* 16.00 or 0.25 */
        p.msrc[MSRC_RATIO][0] = X1;
        p.msrc[MSRC_FINE][0] = X1;
        p.mdepth[MSRC_RATIO][0] = pass ? 24 : -24;
        p.mdepth[MSRC_FINE][0] = pass ? 100 : -100;
        p.g[BEND_RANGE] = 48;
        p.g[BEND_TARGETS] = 15;
        engine_init_v3(&p);
        engine_cc(1, 127);
        engine_bend(pass ? 16383 : 0);
        engine_note(0, pass ? 127 : 0, 100);
        run_ticks(600);
        vs = voice_slot_of(0);
        assert(vs >= 0);
        for (int k = 0; k < VOICES; k++) {
            float inc = syn.v[k].op[0].inc;
            if (syn.v[k].active)
                assert(isfinite(inc) && inc > 0.f && inc <= .45f + 1e-6f);
        }
    }
    printf("  Ratio continuous semitones on harmonic base (+-7, -19, combined Fine), bounds and OFF OK\n");
}

static void test_level_mix_only_bounded(void)
{
    PatchV3 p, refp;
    static int32_t ref_pcm[256 * 60], active0_pcm[256 * 60];
    carrier_patch(&p, 3);
    p.v[MIX][0] = 40;
    p.v[INDEX][0] = 60;
    p.v[PM_SRC][0] = O2; /* PM excursion present from O2 */
    refp = p;

    engine_init_v3(&refp);
    engine_note(0, 60, 100);
    run_blocks(10);
    render_blocks(ref_pcm, 60);
    float ref_pm_target = syn.target[0].pm, ref_base = syn.target[0].base, ref_pd = syn.target[0].pd;
    engine_stop();

    /* Level route on X1 with CC=0 gives zero Level offset after settling and renders bit-identical PCM. */
    p.msrc[MSRC_LEVEL][0] = X1;
    p.mdepth[MSRC_LEVEL][0] = 100;
    engine_init_v3(&p);
    engine_cc_map((const uint8_t[]){1, 2, 11, 64});
    engine_cc(1, 0);
    engine_note(0, 60, 100);
    run_blocks(10);
    render_blocks(active0_pcm, 60);
    int vs = voice_slot_of(0);
    assert(vs >= 0);
    assert(syn.target[0].pm == ref_pm_target && syn.target[0].base == ref_base && syn.target[0].pd == ref_pd);
    if (memcmp(ref_pcm, active0_pcm, sizeof ref_pcm) != 0) {
        printf("Level route at zero offset altered PCM: rcur=%g mout=%g\n",
               syn.v[vs].rcur[MSRC_LEVEL][0], syn.v[vs].mout[0]);
    }
    assert(memcmp(ref_pcm, active0_pcm, sizeof ref_pcm) == 0);

    engine_cc(1, 127);
    run_ticks(500);
    assert(syn.v[vs].mout[0] > 0.999f); /* 0.40 + 1.0 clamped to 1.0 */
    assert(syn.target[0].pm == ref_pm_target && syn.target[0].base == ref_base && syn.target[0].pd == ref_pd);

    p.mdepth[MSRC_LEVEL][0] = -100;
    engine_set_v3(&p);
    run_ticks(500);
    assert(syn.v[vs].mout[0] < 0.001f); /* 0.40 - 1.0 clamped to 0 */
    engine_cc(1, 0);
    run_ticks(500);
    assert(fabsf(syn.v[vs].mout[0] - 0.40f) < 0.002f);
    engine_stop();

    /* Bipolar KEY source polarity: C5 (KEY +0.25) vs C3 (KEY -0.25) at +depth. */
    p.msrc[MSRC_LEVEL][0] = KEY;
    p.mdepth[MSRC_LEVEL][0] = 100;
    p.v[MIX][0] = 50;
    engine_init_v3(&p);
    engine_note(0, 72, 100);
    run_ticks(500);
    float m_hi = syn.v[voice_slot_of(0)].mout[0];
    engine_note(0, 72, 0);
    run_ticks(300);
    engine_note(1, 48, 100);
    run_ticks(500);
    float m_lo = syn.v[voice_slot_of(1)].mout[0];
    engine_stop();
    assert(m_hi > 0.60f && m_hi <= 1.0f);
    assert(m_lo < 0.40f && m_lo >= 0.0f && m_hi > m_lo);
    printf("  Level mix-only gain bounded [0,1], PM excursion bit-untouched, bipolar polarity OK (%.3f / %.3f)\n", m_hi, m_lo);
}

static void test_all_sources_and_polyphony(void)
{
    static const uint8_t ctrl_sources[15] = {NONE, E1, E2, E3, E4, L1, L2, L3, L4, VEL, KEY, X1, X2, X3, X4};
    PatchV3 p;
    for (int k = 0; k < 15; k++) {
        carrier_patch(&p, 3);
        for (int i = 0; i < 4; i++) {
            p.v[SUSTAIN][i] = 100;
            p.v[SHAPE][i] = i;
            p.v[RATE][i] = 60;
        }
        p.msrc[MSRC_RATIO][0] = ctrl_sources[k];
        p.mdepth[MSRC_RATIO][0] = 24;
        engine_init_v3(&p);
        engine_cc_map((const uint8_t[]){1, 2, 11, 64});
        engine_cc(1, 100); engine_cc(2, 80);
        engine_note(0, 66, 105); engine_note(1, 63, 70); engine_note(2, 71, 115); engine_note(3, 59, 50);
        run_ticks(300);
        for (int v = 0; v < VOICES; v++) {
            assert(isfinite(syn.v[v].rcur[MSRC_RATIO][0]));
            assert(syn.v[v].rcur[MSRC_RATIO][0] >= -24.001f && syn.v[v].rcur[MSRC_RATIO][0] <= 24.001f);
            assert(syn.v[v].op[0].inc > 0.f && syn.v[v].op[0].inc <= .45f + 1e-6f);
        }
        engine_stop();
    }

    /* Both polarities on unipolar VEL source. */
    carrier_patch(&p, 3);
    p.msrc[MSRC_RATIO][0] = VEL;
    p.mdepth[MSRC_RATIO][0] = 12;
    engine_init_v3(&p);
    engine_note(0, 69, 100);
    run_ticks(500);
    int vs = voice_slot_of(0);
    float inc_pos = syn.v[vs].op[0].inc, base_inc = syn.v[vs].hz * syn.target[0].pitch / FS;
    p.mdepth[MSRC_RATIO][0] = -12;
    engine_set_v3(&p);
    run_ticks(500);
    float inc_neg = syn.v[vs].op[0].inc;
    assert(inc_pos > base_inc * 1.2f && inc_neg < base_inc * 0.85f && inc_pos > inc_neg);

    /* Per-voice VEL route independence: distinct velocities -> distinct ordered rcur. */
    carrier_patch(&p, 3);
    for (int i = 0; i < 4; i++) p.v[RATIO][i] = 3;
    p.msrc[MSRC_RATIO][0] = VEL;
    p.mdepth[MSRC_RATIO][0] = 20;
    engine_init_v3(&p);
    engine_note(10, 60, 40);
    engine_note(11, 64, 80);
    engine_note(12, 67, 110);
    engine_note(13, 72, 127);
    run_ticks(600);
    int s0 = voice_slot_of(10), s1 = voice_slot_of(11), s2 = voice_slot_of(12), s3 = voice_slot_of(13);
    assert(s0 >= 0 && s1 >= 0 && s2 >= 0 && s3 >= 0 && s0 != s1 && s2 != s3);
    float r0 = syn.v[s0].rcur[MSRC_RATIO][0], r1 = syn.v[s1].rcur[MSRC_RATIO][0];
    float r2 = syn.v[s2].rcur[MSRC_RATIO][0], r3 = syn.v[s3].rcur[MSRC_RATIO][0];
    assert(r0 < r1 && r1 < r2 && r2 < r3 && r3 - r0 > 5.f);

    /* Per-voice KEY route independence: C4 vs C5 gives KEY 0 vs +0.25. */
    p.msrc[MSRC_RATIO][0] = KEY;
    p.mdepth[MSRC_RATIO][0] = 12;
    engine_init_v3(&p);
    engine_note(10, 60, 100);
    engine_note(11, 72, 100);
    run_ticks(600);
    float rk_c4 = syn.v[voice_slot_of(10)].rcur[MSRC_RATIO][0];
    float rk_c5 = syn.v[voice_slot_of(11)].rcur[MSRC_RATIO][0];
    assert(rk_c4 < 0.05f && rk_c5 > 2.f && rk_c5 < 3.5f);
    engine_stop();
    printf("  15 sources bounded, VEL polarity, polyphonic VEL/KEY per-voice route order OK\n");
}

static void test_smoothing_and_neutral_return(void)
{
    PatchV3 p;
    carrier_patch(&p, 3);
    p.msrc[MSRC_RATIO][0] = X1; p.mdepth[MSRC_RATIO][0] = 24;
    p.msrc[MSRC_FINE][0] = X1;  p.mdepth[MSRC_FINE][0] = 100;
    p.msrc[MSRC_LEVEL][0] = X1; p.mdepth[MSRC_LEVEL][0] = 100;
    engine_init_v3(&p);
    engine_cc_map((const uint8_t[]){1, 2, 11, 64});
    engine_cc(1, 127);
    engine_note(0, 60, 110);
    run_ticks(500);
    int vs = voice_slot_of(0);

    p.mdepth[MSRC_RATIO][0] = -24;
    p.mdepth[MSRC_FINE][0] = -100;
    engine_set_v3(&p);
    float prev_rcur = syn.v[vs].rcur[MSRC_RATIO][0], prev_inc = syn.v[vs].op[0].inc;
    for (int t = 0; t < 200; t++) {
        engine_render(lr_tick, TICK, 4096);
        float rc = syn.v[vs].rcur[MSRC_RATIO][0];
        float ic = syn.v[vs].op[0].inc;
        /* approach(a, b, .135): moves monotonically toward target, never overshoots. */
        assert(fabsf(rc - prev_rcur) <= .135f * 50.f + 1e-4f);
        assert(rc <= prev_rcur + 1e-5f && rc >= -24.001f);
        assert(fabsf(ic - prev_inc) < 0.09f);
        for (int j = 0; j < 2 * TICK; j++)
            assert(abs(lr_tick[j]) <= 8388607);
        prev_rcur = rc;
        prev_inc = ic;
    }

    p.msrc[MSRC_RATIO][0] = L1;
    p.mdepth[MSRC_RATIO][0] = 18;
    engine_set_v3(&p);
    prev_rcur = syn.v[vs].rcur[MSRC_RATIO][0];
    for (int t = 0; t < 6; t++) {
        engine_render(lr_tick, TICK, 4096);
        float rc = syn.v[vs].rcur[MSRC_RATIO][0];
        assert(fm_fabsf(rc) <= fm_fabsf(prev_rcur) + 1e-5f);
        prev_rcur = rc;
    }

    /* Return all sources to OFF: after settle exact v2 neutral state and inc values. */
    p.msrc[MSRC_RATIO][0] = NONE; p.msrc[MSRC_FINE][0] = NONE; p.msrc[MSRC_LEVEL][0] = NONE;
    engine_set_v3(&p);
    run_ticks(800);
    assert(syn.v[vs].rsrc[MSRC_RATIO][0] == NONE && syn.v[vs].rcur[MSRC_RATIO][0] == 0.f);
    assert(syn.v[vs].rsrc[MSRC_FINE][0] == NONE && syn.v[vs].rcur[MSRC_FINE][0] == 0.f);
    assert(syn.v[vs].rsrc[MSRC_LEVEL][0] == NONE && syn.v[vs].rcur[MSRC_LEVEL][0] == 0.f);
    assert(syn.v[vs].mout[0] == syn.gain[0].mix);
    float base_inc = syn.v[vs].hz * syn.target[0].pitch / FS;
    assert(fabsf(syn.v[vs].op[0].inc - base_inc) < 1e-7f);
    engine_stop();
    printf("  smoothing ramps/crossfade bounded, exact return to neutral state after OFF OK\n");
}

#if FM1B_CPU2
static void scenario_cpu2_routes(const PatchV3 *p, int32_t *out, int blocks)
{
    engine_init_v3(p);
    engine_cc_map((const uint8_t[]){1, 2, 11, 64});
    engine_cc(1, 110);
    engine_note(1, 60, 100); engine_note(2, 64, 70); engine_note(3, 67, 120); engine_note(4, 72, 55);
    for (int b = 0; b < blocks; b++) {
        if (b == 50) engine_note(2, 64, 0);
        if (b == 80) engine_note(5, 74, 90);
        engine_render(out + b * 256, 128, 4096);
    }
    engine_stop();
}

static void test_cpu2_routes(void)
{
    PatchV3 p;
    carrier_patch(&p, 3);
    for (int i = 0; i < 4; i++) {
        p.v[MIX][i] = 80;
        p.msrc[MSRC_RATIO][i] = (int8_t)(i % 2 ? VEL : X1);
        p.mdepth[MSRC_RATIO][i] = (int8_t)(18 - 5 * i);
        p.msrc[MSRC_FINE][i] = KEY;
        p.mdepth[MSRC_FINE][i] = (int8_t)(i & 1 ? 60 : -70);
        p.msrc[MSRC_LEVEL][i] = (int8_t)(i == 0 ? VEL : X1);
        p.mdepth[MSRC_LEVEL][i] = (int8_t)(i & 1 ? -60 : 80);
    }
    const int N = 160;
    int32_t *ref = malloc(sizeof(int32_t) * 256 * N);
    int32_t *split = malloc(sizeof(int32_t) * 256 * N);
    int32_t *fall = malloc(sizeof(int32_t) * 256 * N);
    int32_t *refused = malloc(sizeof(int32_t) * 256 * N);
    assert(ref && split && fall && refused);

    c2_on = 0; c2_accept = 1; c2_fail_wait = 0; c2_corrupt = 0;
    c2_runs = c2_waits = 0;
    scenario_cpu2_routes(&p, ref, N);
    assert(c2_runs == 0);

    c2_on = 1; c2_runs = c2_waits = 0;
    scenario_cpu2_routes(&p, split, N);
    assert(c2_runs >= N && c2_waits >= N);
    int maxdiff = 0;
    for (int i = 0; i < 256 * N; i++) {
        int d = abs(ref[i] - split[i]);
        if (d > maxdiff) maxdiff = d;
    }
    /* Stereo bus merge order (v0+v1)+(v2+v3) vs sequential differs by float rounding;
     * DC blocker carries that tiny rounding (~3 LSB max over 160 blocks, ~1e-6 relative). */
    assert(maxdiff <= 8);

    c2_fail_wait = 1; c2_corrupt = 1;
    c2_runs = c2_waits = 0;
    scenario_cpu2_routes(&p, fall, N);
    assert(c2_runs >= N && c2_waits >= N);
    assert(memcmp(split, fall, sizeof(int32_t) * 256 * N) == 0);

    c2_fail_wait = 0; c2_corrupt = 0; c2_accept = 0;
    c2_runs = c2_waits = 0;
    scenario_cpu2_routes(&p, refused, N);
    assert(c2_runs >= N && c2_waits == 0);
    assert(memcmp(ref, refused, sizeof(int32_t) * 256 * N) == 0);

    free(ref); free(split); free(fall); free(refused);
    printf("  CPU2 route split (max PCM diff %d LSB), exact fallback with route-state corruption, exact refusal OK\n", maxdiff);
}
#endif

int main(void)
{
    test_neutral_pcm_bit_identical();
    test_ratio_and_fine_continuous();
    test_level_mix_only_bounded();
    test_all_sources_and_polyphony();
    test_smoothing_and_neutral_return();
#if FM1B_CPU2
    test_cpu2_routes();
#else
    printf("  (1-core build: CPU2 split checks skipped)\n");
#endif
    printf("OK. Lot 12 v3 Ratio/Fine/Level route DSP tests passed\n");
    return 0;
}
