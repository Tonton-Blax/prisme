/* PRISME 03 lot 13.2 — targeted Plate C (22.05 kHz) tests. */
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "engine.c"

#define N 4096
static float inL[N], inR[N], outL[N], outR[N];
static FxReverbPlateHalf direct, expected_plate;
static FxChorusDouble expected_chorus;
static int32_t pcm[2 * TICK];

static void fill_input(int n)
{
    for (int i = 0; i < n; i++) {
        inL[i] = .35f * sinf(6.28318530717959f * 330.f * i / FS) + .01f * (i % 7);
        inR[i] = .30f * sinf(6.28318530717959f * 517.f * i / FS) - .01f * (i % 5);
    }
}

static void blocks(FxReverbPlateHalf *s, float *l, float *r, int n)
{
    assert(n % 128 == 0);
    for (int off = 0; off < n; off += 128)
        fx_reverb_plate_half_process(s, l + off, r + off, 128);
}

static void test_exact_bypass(void)
{
    fill_input(N);
    memcpy(outL, inL, sizeof inL);
    memcpy(outR, inR, sizeof inR);
    fx_reverb_plate_half_init(&direct, .55f, .65f, .65f, 0.f);
    blocks(&direct, outL, outR, N);
    /* Dry is never delayed or filtered by either wet conversion FIR. */
    assert(memcmp(outL, inL, sizeof inL) == 0 && memcmp(outR, inR, sizeof inR) == 0);

    fx_reverb_plate_half_set(&direct, .55f, .65f, .65f, .45f);
    blocks(&direct, outL, outR, N);
    fx_reverb_plate_half_set(&direct, .55f, .65f, .65f, 0.f);
    for (int off = 0; off < 12032; off += 128) {
        float l[128], r[128];
        for (int j = 0; j < 128; j++) {
            int i = off + j;
            l[j] = .2f * sinf(6.28318530717959f * 997.f * i / FS);
            r[j] = .2f * sinf(6.28318530717959f * 443.f * i / FS);
        }
        fx_reverb_plate_half_process(&direct, l, r, 128);
    }
    memcpy(outL, inL, 1024 * sizeof(float));
    memcpy(outR, inR, 1024 * sizeof(float));
    blocks(&direct, outL, outR, 1024);
    assert(memcmp(outL, inL, 1024 * sizeof(float)) == 0);
    assert(memcmp(outR, inR, 1024 * sizeof(float)) == 0);
    puts("  ok Plate C Mix=0 bit-exact dry (init and settled), wet-only FIR");
}

static void test_silence_tail_and_stability(void)
{
    memset(inL, 0, sizeof inL);
    memset(inR, 0, sizeof inR);
    memcpy(outL, inL, sizeof inL);
    memcpy(outR, inR, sizeof inR);
    fx_reverb_plate_half_init(&direct, .55f, .65f, .65f, .45f);
    blocks(&direct, outL, outR, N);
    for (int i = 0; i < N; i++)
        assert(outL[i] == 0.f && outR[i] == 0.f);

    /* Same moderate-decay impulse condition as the 13A study. */
    fx_reverb_plate_half_init(&direct, .55f, .25f, .65f, 1.f);
    int last = -1, clear_blocks = 0;
    const int total = 6 * FS;
    for (int off = 0; off < total; off += 128) {
        float l[128] = {0}, r[128] = {0};
        if (off == 0)
            l[0] = r[0] = 1.f;
        fx_reverb_plate_half_process(&direct, l, r, 128);
        int nonzero = 0;
        for (int j = 0; j < 128; j++) {
            assert(isfinite(l[j]) && isfinite(r[j]));
            if (l[j] != 0.f || r[j] != 0.f) {
                last = off + j;
                nonzero = 1;
            }
        }
        clear_blocks = nonzero ? 0 : clear_blocks + 1;
        if (clear_blocks >= 8)
            break;
    }
    assert(last >= 0 && last < 5.2 * FS && clear_blocks >= 8);
    printf("  ok Plate C exact-zero tail: last=%d (%.3f s), clear blocks=%d\n",
           last, last / (double)FS, clear_blocks);

    /* One high-feedback stress, not a performance sweep. */
    fx_reverb_plate_half_init(&direct, 1.f, 1.f, 1.f, 1.f);
    unsigned rng = 0x12345678u;
    float peak = 0.f;
    for (int off = 0; off < 2 * FS; off += 128) {
        float l[128], r[128];
        for (int j = 0; j < 128; j++) {
            int i = off + j;
            rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
            float noise = (float)(rng & 0xffffffu) / 8388607.5f - 1.f;
            float x = i < FS ? .8f * sinf(6.28318530717959f * 997.f * i / FS) + .2f * noise : 0.f;
            l[j] = x;
            r[j] = i < FS ? .7f * sinf(6.28318530717959f * 431.f * i / FS) + .2f * noise : 0.f;
        }
        fx_reverb_plate_half_process(&direct, l, r, 128);
        for (int j = 0; j < 128; j++) {
            assert(isfinite(l[j]) && isfinite(r[j]));
            peak = fmaxf(peak, fmaxf(fabsf(l[j]), fabsf(r[j])));
        }
    }
    assert(peak < 4.f);
    printf("  ok Plate C high-feedback finite stress, peak %.3f\n", peak);
}

static void test_engine_after_chorus_and_smoothing(void)
{
    PatchV3 p;
    factory_v3(&p, 0); /* GLASS reference voice and settings */
    p.fx[FX_PL_SIZE] = 55;
    p.fx[FX_PL_DECAY] = 65;
    p.fx[FX_PL_TONE] = 65;
    p.fx[FX_PL_MIX] = 30;
    engine_init_v3(&p);
    fx_chorus_double_init(&expected_chorus, .20f, .25f, .50f, 0.f);
    fx_reverb_plate_half_init(&expected_plate, .55f, .65f, .65f, .30f);
    static const int midi[4] = {48, 55, 64, 70};
    static const int vel[4] = {105, 88, 92, 78};
    for (int k = 0; k < 4; k++)
        engine_note(1000 + midi[k], midi[k], vel[k]);

    int changed = 0;
    for (int t = 0; t < 64; t++) {
        float l[TICK], r[TICK];
        engine_render(pcm, TICK, 4096);
        memcpy(l, host_bus, sizeof l);
        memcpy(r, host_bus_r, sizeof r);
        fx_chorus_double_process(&expected_chorus, l, r, TICK);
        /* The lot-13.1 post-Chorus tap is unchanged by the new second stage. */
        assert(memcmp(l, host_fx, sizeof l) == 0);
        assert(memcmp(r, host_fx_r, sizeof r) == 0);
        fx_reverb_plate_half_process(&expected_plate, l, r, TICK);
        assert(memcmp(l, host_plate, sizeof l) == 0);
        assert(memcmp(r, host_plate_r, sizeof r) == 0);
        if (memcmp(host_fx, host_plate, sizeof l) != 0 ||
            memcmp(host_fx_r, host_plate_r, sizeof r) != 0)
            changed = 1;
        for (int j = 0; j < 2 * TICK; j++)
            assert(abs(pcm[j]) <= 8388607);
    }
    assert(changed);

    float old_mix = plate.mix;
    p.fx[FX_PL_MIX] = 0;
    engine_set_v3(&p);
    assert(plate.tmix == 0.f && plate.mix == old_mix);
    engine_render(pcm, TICK, 4096);
    assert(plate.mix < old_mix && plate.mix > 0.f);
    engine_stop();
    puts("  ok engine: Chorus A unchanged, Plate C next on CPU0, v3 Mix smoothed");
}

int main(void)
{
    test_exact_bypass();
    test_silence_tail_and_stability();
    test_engine_after_chorus_and_smoothing();
    puts("Plate C tests passed");
    return 0;
}
