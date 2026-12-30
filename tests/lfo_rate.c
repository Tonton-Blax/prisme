/* P2.3 — production LFO Rate modulation, sampling and transition tests. */
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "engine.c"

static int32_t pcm[2 * TICK];

#if FM1B_CPU2
static int c2_on = 1, c2_accept = 1, c2_fail_wait = 0, c2_corrupt = 0;
int plat_cpu2_set(int on) { c2_on = on; return 0; }
int plat_cpu2_on(void) { return c2_on; }
int plat_cpu2_run(void (*fn)(uint32_t), uint32_t arg)
{
    if (!c2_accept)
        return 0;
    fn(arg);
    if (c2_corrupt) {
        work[0].op[0].phase = .371f;
        syn.lfo_rate[2].rate[0] = 99.f;
        syn.lfo_cache[2].multiplier[0] = 99.f;
        syn.lfo_rate[3].phase[0] = 99.f;
        syn.lfo_rate[3].mix[0] = 99.f;
    }
    return 1;
}
int plat_cpu2_wait(void) { return c2_fail_wait ? -1 : 0; }
#endif

static void tick(void)
{
    engine_render(pcm, TICK, 4096);
    for (int i = 0; i < 2 * TICK; i++) {
        assert(isfinite((float)pcm[i]));
        assert(pcm[i] >= -8388607 && pcm[i] <= 8388607);
    }
}
static void ticks(int n) { while (n-- > 0) tick(); }
static int voice_slot(int id)
{
    for (int i = 0; i < VOICES; i++)
        if (syn.v[i].active && syn.v[i].id == id)
            return i;
    return -1;
}
static void carrier(PatchV4 *p)
{
    patch_v4_defaults(p);
    for (int i = 0; i < 4; i++) {
        p->v[INDEX][i] = i == 0 ? 50 : 0;
        p->v[AMOUNT][i] = 0;
        p->v[DEPTH][i] = 0;
        p->v[PM_SRC][i] = i == 0 ? L1 : NONE;
        p->v[PD_SRC][i] = NONE;
        p->v[PM_MOD_SRC][i] = NONE;
        p->v[PM_MOD][i] = 0;
        p->v[RATIO][i] = 3;
        p->v[FINE][i] = 0;
        p->v[MIX][i] = i == 0 ? 100 : 0;
        p->v[ATTACK][i] = 0;
        p->v[DECAY][i] = 0;
        p->v[SUSTAIN][i] = 100;
        p->v[RELEASE][i] = 20;
        p->v[RATE][i] = 20;
        p->v[SHAPE][i] = 0;
        p->v[RESET][i] = 1;
    }
    p->g[FILTER_ON] = 0;
    p->g[PLAY_MODE] = PLAY_POLY;
}

static void test_multiplier_and_ratios(void)
{
    assert(fabsf(lfo_rate_multiplier(.25f, 1.f) - 2.f) < 1e-6f);
    assert(fabsf(lfo_rate_multiplier(-.25f, 1.f) - .5f) < 1e-6f);
    assert(fabsf(lfo_rate_multiplier(.25f, -1.f) - .5f) < 1e-6f);
    assert(fabsf(lfo_rate_multiplier(-.25f, -1.f) - 2.f) < 1e-6f);
    assert(fabsf(lfo_rate_multiplier(1.f, 1.f) - 16.f) < 1e-5f);
    assert(fabsf(lfo_rate_multiplier(-1.f, 1.f) - 1.f / 16.f) < 1e-6f);
    assert(fabsf(lfo_rate_multiplier(1.f, -1.f) - 1.f / 16.f) < 1e-6f);
    assert(fabsf(lfo_rate_multiplier(-1.f, -1.f) - 16.f) < 1e-5f);
    assert(lfo_rate_increment(.03f, 1.f, 1.f) <= .45f);
    assert(lfo_rate_increment(.03f, -1.f, 1.f) > 0.f);

    static const float depths[] = {-.1f, -.25f, .25f, .1f};
    for (unsigned k = 0; k < sizeof depths / sizeof *depths; k++) {
        PatchV4 p;
        carrier(&p);
        p.lfo_rsrc[0] = VEL;
        p.lfo_rdepth[0] = (int8_t)(depths[k] * 100.f);
        engine_init_v4(&p);
        engine_note(1, 60, 127);
        ticks(250);
        int slot = voice_slot(1);
        assert(slot >= 0);
        LfoRate *r = &syn.lfo_rate[slot];
        float ratio = r->rate[0] / syn.speed[0];
        float want = lfo_rate_multiplier(depths[k], 1.f);
        assert(fabsf(ratio - want) < 3e-4f);
        assert(r->mix[0] == 1.f && r->phase[0] >= 0.f && r->phase[0] < 1.f);
        assert(r->rate[0] > 0.f && r->rate[0] <= .45f);
        printf("  Rate depth %+3.0f%%: ratio %.6f (want %.6f)\n",
               depths[k] * 100.f, ratio, want);
    }
}

static void test_free_reset_and_polyphony(void)
{
    PatchV4 p;
    carrier(&p);
    p.lfo_rsrc[0] = VEL;
    p.lfo_rdepth[0] = 25;
    p.v[RESET][0] = 0; /* FREE */
    engine_init_v4(&p);
    ticks(10);
    engine_note(1, 60, 64);
    int a = voice_slot(1);
    assert(a >= 0);
    assert(syn.lfo_rate[a].mix[0] == 1.f);
    assert(syn.lfo_rate[a].phase[0] == syn.freephase[0]);
    float common = syn.freephase[0];
    engine_note(2, 72, 127);
    int b = voice_slot(2);
    assert(b >= 0 && syn.lfo_rate[b].phase[0] == common);
    ticks(100);
    assert(syn.lfo_rate[a].phase[0] != syn.lfo_rate[b].phase[0]);
    assert(syn.lfo_rate[a].rate[0] != syn.lfo_rate[b].rate[0]);

    /* OFF FREE still uses the common phase, independent of velocity. */
    p.lfo_rsrc[0] = NONE;
    engine_init_v4(&p);
    engine_note(1, 60, 30);
    engine_note(2, 72, 127);
    tick();
    a = voice_slot(1); b = voice_slot(2);
    assert(a >= 0 && b >= 0);
    assert(syn.lfo_rate[a].mix[0] == 0.f && syn.lfo_rate[b].mix[0] == 0.f);
    assert(syn.v[a].op[0].last == syn.v[b].op[0].last);

    /* Modulated RESET starts at zero; legacy RESET remains independent. */
    carrier(&p);
    p.lfo_rsrc[0] = VEL;
    p.lfo_rdepth[0] = 25;
    p.v[RESET][0] = 1;
    engine_init_v4(&p);
    engine_note(1, 60, 100);
    a = voice_slot(1);
    assert(a >= 0 && syn.lfo_rate[a].phase[0] == 0.f && syn.lfo_rate[a].mix[0] == 1.f);
    tick();
    assert(syn.lfo_rate[a].phase[0] == syn.lfo_rate[a].rate[0]);
    printf("  FREE common-phase start, RESET zero start and per-voice evolution OK\n");
}

static float source_before(int src, Voice *v, const float *last, const float *env)
{
    if (src >= E1 && src <= E4)
        return env[src - E1];
    if (src >= L1 && src <= L4)
        return last[src - L1];
    if (src == VEL)
        return v->velocity;
    if (src == KEY)
        return key_norm(v->key);
    return 0.f;
}

static void test_previous_tick_sampling(void)
{
    PatchV4 p;
    carrier(&p);
    p.lfo_rsrc[0] = L1; p.lfo_rdepth[0] = 25;  /* auto */
    p.lfo_rsrc[1] = L1; p.lfo_rdepth[1] = -25; /* cross, same old L1 endpoint */
    p.lfo_rsrc[2] = E1; p.lfo_rdepth[2] = 50;
    p.lfo_rsrc[3] = VEL; p.lfo_rdepth[3] = 25;
    for (int i = 0; i < 4; i++)
        p.v[SHAPE][i] = (int8_t)i;
    engine_init_v4(&p);
    engine_note(1, 60, 100);
    ticks(5);
    int slot = voice_slot(1);
    assert(slot >= 0);
    Voice *v = &syn.v[slot];
    LfoRate *r = &syn.lfo_rate[slot];

    for (int step = 0; step < 20; step++) {
        float old_last[4], old_env[4], old_phase[4], old_rate[4], old_mix[4], old_speed[4];
        for (int i = 0; i < 4; i++) {
            old_last[i] = v->op[i].last;
            old_env[i] = syn.resp[slot].env_out[i];
            old_phase[i] = r->phase[i];
            old_rate[i] = r->rate[i];
            old_mix[i] = r->mix[i];
            old_speed[i] = syn.speed[i];
        }
        float want_rate[4], want_mix[4], want_phase[4];
        for (int i = 0; i < 4; i++) {
            int src = syn.lfo_rsrc_t[i];
            float depth = syn.lfo_rdepth_t[i];
            int active = src != NONE && depth != 0.f;
            float base = approach(old_speed[i], syn.target[i].rate, .10f);
            float source = active ? source_before(src, v, old_last, old_env) : 0.f;
            float target = active ? lfo_rate_increment(base, depth, source) : base;
            if (!active && old_mix[i] == 0.f) {
                want_rate[i] = base;
                want_mix[i] = 0.f;
                want_phase[i] = old_phase[i];
            } else {
                want_rate[i] = approach(old_rate[i], target, .10f);
                want_mix[i] = approach(old_mix[i], active ? 1.f : 0.f, .10f);
                want_phase[i] = old_phase[i] + want_rate[i];
                if (want_phase[i] >= 1.f)
                    want_phase[i] -= 1.f;
            }
        }
        tick();
        for (int i = 0; i < 4; i++) {
            assert(fabsf(r->rate[i] - want_rate[i]) < 2e-6f);
            assert(fabsf(r->mix[i] - want_mix[i]) < 2e-6f);
            assert(fabsf(r->phase[i] - want_phase[i]) < 2e-6f);
        }
    }
    printf("  previous-tick source sampling: auto/cross/E/VEL deterministic for 20 ticks OK\n");
}

static void test_catalog_and_envelope_gain(void)
{
    static const int catalogue[] = {NONE, E1, E2, E3, E4, L1, L2, L3, L4,
                                    VEL, KEY, X1, X2, X3, X4};
    for (unsigned k = 0; k < sizeof catalogue / sizeof *catalogue; k++) {
        int src = catalogue[k];
        PatchV4 p;
        carrier(&p);
        p.lfo_rsrc[0] = (int8_t)src;
        p.lfo_rdepth[0] = 25;
        p.env_vel[0] = 100;
        engine_init_v4(&p);
        engine_cc(1, 127);
        engine_note(1, 72, 64);
        ticks(250);
        int slot = voice_slot(1);
        assert(slot >= 0);
        LfoRate *r = &syn.lfo_rate[slot];
        assert(isfinite(r->rate[0]) && r->rate[0] > 0.f && r->rate[0] <= .45f);
        assert(isfinite(r->phase[0]) && r->phase[0] >= 0.f && r->phase[0] < 1.f);
        if (src == NONE) {
            assert(r->mix[0] == 0.f && r->rate[0] == syn.speed[0]);
        } else {
            assert(r->mix[0] == 1.f);
            float source = route_src_val(src, &syn.v[slot]);
            float want = lfo_rate_increment(syn.speed[0], .25f, source);
            assert(fabsf(r->rate[0] - want) < 3e-4f);
        }
        if (src == E1) {
            float raw = syn.v[slot].op[0].env;
            float scaled = syn.resp[slot].env_out[0];
            assert(scaled != raw); /* P2.2 gain is included exactly once */
            assert(route_src_val(E1, &syn.v[slot]) == scaled);
        }
    }
    printf("  OFF/E1-E4/L1-L4/VEL/KEY/X1-X4 catalogue and ENV gain OK\n");
}

static void test_transitions_and_retained_depth(void)
{
    PatchV4 p;
    carrier(&p);
    p.lfo_rsrc[0] = VEL;
    p.lfo_rdepth[0] = 25;
    engine_init_v4(&p);
    engine_note(1, 60, 100);
    ticks(250);
    int slot = voice_slot(1);
    assert(slot >= 0);
    LfoRate *r = &syn.lfo_rate[slot];
    assert(r->mix[0] == 1.f);

    p.lfo_rsrc[0] = NONE; /* depth 25 must be retained */
    engine_set_v4(&p);
    assert(syn.lfo_rdepth_t[0] == .25f);
    float previous = syn.v[slot].op[0].last;
    tick();
    assert(r->mix[0] < 1.f && r->mix[0] > 0.f);
    assert(fabsf(syn.v[slot].op[0].last - previous) < .5f);
    ticks(250);
    assert(r->mix[0] == 0.f && r->rate[0] == syn.speed[0]);
    assert(syn.lfo_rdepth_t[0] == .25f);
    float legacy = slow_wave(syn.target[0].shape,
                             syn.target[0].reset ? syn.v[slot].op[0].lfo : syn.freephase[0]);
    assert(syn.v[slot].op[0].last == legacy);

    /* Depth zero is also exactly legacy after its transition, source retained. */
    p.lfo_rsrc[0] = VEL;
    p.lfo_rdepth[0] = 0;
    engine_set_v4(&p);
    ticks(250);
    assert(r->mix[0] == 0.f && r->rate[0] == syn.speed[0]);
    assert(syn.lfo_rsrc_t[0] == VEL && syn.lfo_rdepth_t[0] == 0.f);
    legacy = slow_wave(syn.target[0].shape,
                       syn.target[0].reset ? syn.v[slot].op[0].lfo : syn.freephase[0]);
    assert(syn.v[slot].op[0].last == legacy);

    /* Restoring depth resumes the retained source with a smooth transition. */
    p.lfo_rdepth[0] = 25;
    engine_set_v4(&p);
    tick();
    assert(r->mix[0] > 0.f && r->mix[0] < 1.f);
    ticks(250);
    assert(r->mix[0] == 1.f);
    float restored = lfo_rate_multiplier(.25f, syn.v[slot].velocity);
    assert(fabsf(r->rate[0] / syn.speed[0] - restored) < 3e-4f);
    printf("  smooth OFF/depth-zero transitions and retained source/depth OK\n");
}

#if FM1B_CPU2
static void cpu2_scenario(const PatchV4 *p, int32_t *out, int n)
{
    engine_init_v4(p);
    engine_note(1, 60, 40);
    engine_note(2, 64, 70);
    engine_note(3, 67, 100);
    engine_note(4, 72, 127);
    for (int t = 0; t < n; t++) {
        if (t == 40)
            engine_set_v4(p);
        if (t == 60)
            engine_note(2, 64, 0);
        tick();
        memcpy(out + t * 2 * TICK, pcm, sizeof pcm);
    }
}
static void test_cpu2_lfo_fallback(void)
{
    enum { N = 120 };
    static int32_t ref[N * 2 * TICK], split[N * 2 * TICK], fall[N * 2 * TICK], refused[N * 2 * TICK];
    PatchV4 p;
    carrier(&p);
    p.g[FILTER_ON] = 1;
    p.g[FILTER_MODEL] = FILTER_LADDER;
    p.lfo_rsrc[0] = L1; p.lfo_rdepth[0] = 25;
    p.lfo_rsrc[1] = L1; p.lfo_rdepth[1] = -25;
    p.lfo_rsrc[2] = VEL; p.lfo_rdepth[2] = 50;
    p.lfo_rsrc[3] = KEY; p.lfo_rdepth[3] = -50;
    c2_on = 0; c2_accept = 1; c2_fail_wait = c2_corrupt = 0;
    cpu2_scenario(&p, ref, N);
    c2_on = 1;
    cpu2_scenario(&p, split, N);
    int maxdiff = 0;
    for (int i = 0; i < N * 2 * TICK; i++) {
        int d = abs(ref[i] - split[i]);
        if (d > maxdiff) maxdiff = d;
    }
    assert(maxdiff <= 2);
    c2_fail_wait = 1; c2_corrupt = 1;
    cpu2_scenario(&p, fall, N);
    assert(memcmp(split, fall, sizeof split) == 0);
    c2_fail_wait = c2_corrupt = 0; c2_accept = 0;
    cpu2_scenario(&p, refused, N);
    assert(memcmp(ref, refused, sizeof ref) == 0);
    printf("  CPU2 LFO Rate: split max %d LSB, exact late/refused fallback OK\n", maxdiff);
}
#endif

int main(void)
{
    printf("P2.3 LFO Rate DSP tests:\n");
    test_multiplier_and_ratios();
    test_free_reset_and_polyphony();
    test_previous_tick_sampling();
    test_catalog_and_envelope_gain();
    test_transitions_and_retained_depth();
#if FM1B_CPU2
    test_cpu2_lfo_fallback();
#endif
    printf("OK. Engine %zu B, Voice %zu B, LfoRate %zu B, LfoCache %zu B\n",
           sizeof syn, sizeof(Voice), sizeof(LfoRate), sizeof(LfoCache));
    return 0;
}
