/* PRISME 03 lot 13.1 — targeted Chorus A (Double) tests.
 * Includes the production engine translation unit, as the other DSP tests do. */
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "engine.c"

#define N 4096
static float inL[N], inR[N], outL[N], outR[N];
static FxChorusDouble direct, expected;
static int32_t pcm[2 * TICK];

static void fill_input(int n)
{
    for (int i = 0; i < n; i++) {
        inL[i] = .35f * sinf(6.28318530717959f * 330.f * i / FS) + .01f * (i % 7);
        inR[i] = .30f * sinf(6.28318530717959f * 517.f * i / FS) - .01f * (i % 5);
    }
}

static void blocks(FxChorusDouble *s, float *l, float *r, int n)
{
    assert(n % 128 == 0);
    for (int off = 0; off < n; off += 128)
        fx_chorus_double_process(s, l + off, r + off, 128);
}

static void test_exact_bypass_and_width(void)
{
    fill_input(N);
    memcpy(outL, inL, sizeof inL);
    memcpy(outR, inR, sizeof inR);
    fx_chorus_double_init(&direct, .30f, .55f, .85f, 0.f);
    blocks(&direct, outL, outR, N);
    assert(memcmp(outL, inL, sizeof inL) == 0 && memcmp(outR, inR, sizeof inR) == 0);

    /* A live return to zero settles, then is again bit-exact, not merely quiet. */
    fx_chorus_double_set(&direct, .30f, .55f, .85f, .45f);
    blocks(&direct, outL, outR, N);
    fx_chorus_double_set(&direct, .30f, .55f, .85f, 0.f);
    for (int off = 0; off < 12032; off += 128) {
        float l[128], r[128];
        for (int j = 0; j < 128; j++) {
            int i = off + j;
            l[j] = .2f * sinf(6.28318530717959f * 997.f * i / FS);
            r[j] = .2f * sinf(6.28318530717959f * 443.f * i / FS);
        }
        fx_chorus_double_process(&direct, l, r, 128);
    }
    memcpy(outL, inL, 1024 * sizeof(float));
    memcpy(outR, inR, 1024 * sizeof(float));
    blocks(&direct, outL, outR, 1024);
    assert(memcmp(outL, inL, 1024 * sizeof(float)) == 0);
    assert(memcmp(outR, inR, 1024 * sizeof(float)) == 0);

    /* Width 0 collapses only the wet signal to exact dual mono. */
    memcpy(outL, inL, sizeof inL);
    memcpy(outR, inR, sizeof inR);
    fx_chorus_double_init(&direct, .30f, .55f, 0.f, 1.f);
    blocks(&direct, outL, outR, N);
    for (int i = 0; i < N; i++) {
        assert(isfinite(outL[i]) && isfinite(outR[i]));
        assert(memcmp(&outL[i], &outR[i], sizeof(float)) == 0);
    }
    puts("  ok chorus Mix=0 bit-exact (init and settled), Width=0 dual-mono wet");
}

static void test_finite_tail(void)
{
    memset(inL, 0, sizeof inL);
    memset(inR, 0, sizeof inR);
    inL[0] = inR[0] = 1.f;
    memcpy(outL, inL, sizeof inL);
    memcpy(outR, inR, sizeof inR);
    fx_chorus_double_init(&direct, .30f, .55f, .85f, 1.f);
    blocks(&direct, outL, outR, N);
    int last = -1;
    for (int i = 0; i < N; i++) {
        assert(isfinite(outL[i]) && isfinite(outR[i]));
        if (outL[i] != 0.f || outR[i] != 0.f)
            last = i;
    }
    assert(last >= 0 && last < 1500);
    printf("  ok chorus finite impulse tail, last nonzero frame %d\n", last);
}

static void test_engine_insert_and_smoothing(void)
{
    PatchV3 p;
    factory_v3(&p, 2); /* MIST, same voice/pan sum as the listening reference */
    p.fx[FX_CH_RATE] = 30;
    p.fx[FX_CH_DEPTH] = 55;
    p.fx[FX_CH_WIDTH] = 85;
    p.fx[FX_CH_MIX] = 35;
    engine_init_v3(&p);
    fx_chorus_double_init(&expected, .30f, .55f, .85f, .35f);
    static const int midi[3] = {55, 62, 67};
    static const int vel[3] = {95, 85, 90};
    for (int k = 0; k < 3; k++)
        engine_note(1000 + midi[k], midi[k], vel[k]);

    int changed = 0;
    for (int t = 0; t < 64; t++) {
        float l[TICK], r[TICK];
        engine_render(pcm, TICK, 4096);
        memcpy(l, host_bus, sizeof l);
        memcpy(r, host_bus_r, sizeof r);
        fx_chorus_double_process(&expected, l, r, TICK);
        /* Production insertion is exactly one A pass over the dry post-pan sum. */
        if (memcmp(l, host_fx, sizeof l) != 0 || memcmp(r, host_fx_r, sizeof r) != 0) {
            for (int j = 0; j < TICK; j++)
                if (memcmp(&l[j], &host_fx[j], sizeof(float)) != 0 ||
                    memcmp(&r[j], &host_fx_r[j], sizeof(float)) != 0) {
                    printf("FX mismatch t=%d j=%d L %.9g/%.9g R %.9g/%.9g\n", t, j,
                           l[j], host_fx[j], r[j], host_fx_r[j]);
                    break;
                }
            printf("state got r/d/w/m %.9g %.9g %.9g %.9g phase %.9g w %d\n",
                   chorus.rate, chorus.depth, chorus.width, chorus.mix, chorus.phase, chorus.w);
            printf("state exp r/d/w/m %.9g %.9g %.9g %.9g phase %.9g w %d\n",
                   expected.rate, expected.depth, expected.width, expected.mix, expected.phase, expected.w);
        }
        assert(memcmp(l, host_fx, sizeof l) == 0);
        assert(memcmp(r, host_fx_r, sizeof r) == 0);
        if (memcmp(host_bus, host_fx, sizeof l) != 0 ||
            memcmp(host_bus_r, host_fx_r, sizeof r) != 0)
            changed = 1;
        for (int j = 0; j < 2 * TICK; j++)
            assert(abs(pcm[j]) <= 8388607);
    }
    assert(changed);
    assert(chorus.w == expected.w && chorus.phase == expected.phase);

    /* Live v3 edits move targets only; the current Mix moves on subsequent samples. */
    float old_mix = chorus.mix;
    p.fx[FX_CH_MIX] = 0;
    engine_set_v3(&p);
    assert(chorus.tm == 0.f && chorus.mix == old_mix);
    engine_render(pcm, TICK, 4096);
    assert(chorus.mix < old_mix && chorus.mix > 0.f);
    engine_stop();
    puts("  ok engine: one CPU0 post-sum/pre-master A pass, v3 targets smoothed");
}

int main(void)
{
    test_exact_bypass_and_width();
    test_finite_tail();
    test_engine_insert_and_smoothing();
    puts("chorus A tests passed");
    return 0;
}
