/* Lot 4: poly/mono play modes, legato, glide, ADSR modes, voice stealing,
 * stereo spread/buses and the second core's private stereo buses. */
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "engine.c"

#if FM1B_CPU2
/* Host stand-in for the second core. It can run in place (like fm1-base's
 * host), refuse jobs, or simulate a dropped/late job whose copy must be
 * discarded and recomputed locally. */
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

static int32_t pcm[2 * TICK];
static uint32_t packet(int status, int d1, int d2)
{
    return ((uint32_t)(status & 255) << 8) | ((uint32_t)(d1 & 127) << 16) |
           ((uint32_t)(d2 & 127) << 24);
}
static void check_pcm(const int32_t *lr, int n)
{
    for (int i = 0; i < 2 * n; i++) {
        assert(isfinite((float)lr[i]));
        assert(abs(lr[i]) <= 8388607);
    }
}
static void tick(void)
{
    engine_render(pcm, TICK, 4096);
    check_pcm(pcm, TICK);
}
static void ticks(int n)
{
    for (int i = 0; i < n; i++)
        tick();
}
static int find_voice(int id, int held_only)
{
    for (int i = 0; i < VOICES; i++)
        if (syn.v[i].active && syn.v[i].id == id && (!held_only || syn.v[i].held))
            return i;
    return -1;
}
static int find_held(int id)
{
    return find_voice(id, 1);
}
static void tone_patch(Patch *p)
{
    patch_defaults(p);
    p->v[INDEX][0] = 0;
    p->v[PM_SRC][0] = NONE;
    p->v[PD_SRC][0] = NONE;
    p->v[RATIO][0] = 3; /* 1.000 */
    p->v[MIX][0] = 100;
    p->v[ATTACK][0] = 0;
    p->v[DECAY][0] = 0;
    p->v[SUSTAIN][0] = 100;
    p->v[RELEASE][0] = 0;
}
static float hz_of(int midi)
{
    return 440.f * fm_exp2f((midi - 69) / 12.f);
}
static void note_on_id(int id, int midi, int vel)
{
    engine_note(id, midi, vel);
}
static void note_off_id(int id)
{
    engine_note(id, 0, 0);
}

static void test_conversions(void)
{
    static const int xs[] = {0, 1, 7, 32, 64, 100};
    for (unsigned k = 0; k < sizeof xs / sizeof *xs; k++) {
        int x = xs[k], d = duration_ms(x);
        assert(env_time_ms(ENV_NORMAL, ENV_STAGE_ATTACK, x) == d);
        assert(env_time_ms(ENV_NORMAL, ENV_STAGE_DECAY, x) == d);
        assert(env_time_ms(ENV_NORMAL, ENV_STAGE_RELEASE, x) == d);
        int sa = env_time_ms(ENV_SNAPPY, ENV_STAGE_ATTACK, x);
        int sd = env_time_ms(ENV_SNAPPY, ENV_STAGE_DECAY, x);
        int sr = env_time_ms(ENV_SNAPPY, ENV_STAGE_RELEASE, x);
        int aa = env_time_ms(ENV_ANALOG, ENV_STAGE_ATTACK, x);
        int ad = env_time_ms(ENV_ANALOG, ENV_STAGE_DECAY, x);
        int ar = env_time_ms(ENV_ANALOG, ENV_STAGE_RELEASE, x);
        assert(sa == (d + 1) / 2);
        assert(sd == (d * 65 + 50) / 100);
        assert(sr == sd);
        assert(aa == d);
        assert(ad == (d * 125 + 50) / 100);
        assert(ar == ad);
        assert(sa >= 1 && sd >= 1 && sr >= 1 && aa >= 1 && ad >= 1 && ar >= 1);
        /* The floor is one control tick (0.73 ms at 44.1 kHz). */
        assert((float)sa >= (float)(TICK * 1000) / FS);
        assert((float)sd >= (float)(TICK * 1000) / FS);
    }
    /* Mode curves: endpoints, monotonicity, bounds and shapes. */
    static const int modes[] = {ENV_NORMAL, ENV_SNAPPY, ENV_ANALOG};
    static const int stages[] = {ENV_STAGE_ATTACK, ENV_STAGE_DECAY, ENV_STAGE_RELEASE};
    for (unsigned m = 0; m < 3; m++)
        for (unsigned s = 0; s < 3; s++) {
            int mode = modes[m], stage = stages[s];
            float start = env_curve(mode, stage, 0.f);
            float end = env_curve(mode, stage, 1.f);
            assert(isfinite(start) && isfinite(end));
            assert(fabsf(start - (stage == ENV_STAGE_ATTACK ? 0.f : 1.f)) < 1e-6f);
            assert(fabsf(end - (stage == ENV_STAGE_ATTACK ? 1.f : 0.f)) < 1e-6f);
            float prev = start;
            for (int k = 0; k <= 100; k++) {
                float u = k * .01f;
                float v = env_curve(mode, stage, u);
                assert(isfinite(v) && v >= -1e-6f && v <= 1.f + 1e-6f);
                if (stage == ENV_STAGE_ATTACK)
                    assert(v >= prev - 1e-6f);
                else
                    assert(v <= prev + 1e-6f);
                prev = v;
            }
            assert(fabsf(env_curve(mode, stage, -1.f) - start) < 1e-6f);
            assert(fabsf(env_curve(mode, stage, 2.f) - end) < 1e-6f);
        }
    assert(fabsf(env_curve(ENV_NORMAL, ENV_STAGE_ATTACK, .5f) - .5f) < 1e-6f);
    assert(fabsf(env_curve(ENV_NORMAL, ENV_STAGE_DECAY, .25f) - .75f) < 1e-6f);
    assert(fabsf(env_curve(ENV_SNAPPY, ENV_STAGE_ATTACK, .5f) - .5f) < 1e-6f);
    assert(fabsf(env_curve(ENV_SNAPPY, ENV_STAGE_DECAY, .5f) - .25f) < 1e-6f);
    assert(env_curve(ENV_SNAPPY, ENV_STAGE_DECAY, .5f) < env_curve(ENV_NORMAL, ENV_STAGE_DECAY, .5f));
    assert(fabsf(env_curve(ENV_SNAPPY, ENV_STAGE_RELEASE, .5f) - .5f) < 1e-6f);
    assert(env_curve(ENV_ANALOG, ENV_STAGE_ATTACK, .5f) > .5f);
    assert(env_curve(ENV_ANALOG, ENV_STAGE_DECAY, .5f) < .5f);
    assert(env_curve(ENV_ANALOG, ENV_STAGE_RELEASE, .5f) < .5f);
    /* Deterministic exponential end, not a truncated asymptote. */
    assert(env_curve(ENV_ANALOG, ENV_STAGE_DECAY, 1.f) == 0.f);
    assert(env_curve(ENV_ANALOG, ENV_STAGE_RELEASE, 1.f) == 0.f);

    assert(glide_ms(0) == 0);
    assert(glide_ms(100) == 2000);
    assert(glide_ms(-5) == 0);
    assert(glide_ms(150) == 2000);
    int prev = 0;
    for (int x = 0; x <= 100; x++) {
        int ms = glide_ms(x);
        if (x == 0)
            assert(ms == 0);
        else {
            assert(ms >= 1 && ms <= 2000 && ms >= prev);
            if (x < 100)
                assert(ms < 2000);
        }
        prev = ms;
    }
    printf("  conversions: normal/snappy/analog times, curves and glide 0..2000 ms\n");
}

static void test_poly_allocation(void)
{
    Patch p;
    tone_patch(&p);
    engine_init(&p);
    static const int order[VOICES] = {0, 2, 1, 3};
    for (int k = 0; k < 4; k++) {
        note_on_id(10 + k, 60 + k * 3, 100);
        int slot = find_held(10 + k);
        assert(slot == order[k]);
        tick();
    }
    assert(engine_count() == 4);
    /* Fifth note steals the oldest held voice (10 in slot 0). */
    note_on_id(14, 72, 100);
    assert(find_held(14) == 0 && find_held(10) < 0);
    assert(find_held(11) == 2 && find_held(12) == 1 && find_held(13) == 3);
    note_on_id(15, 75, 100);
    assert(find_held(15) == 2 && find_held(11) < 0);
    /* A released voice is stolen before any held voice. */
    p.v[RELEASE][0] = 100;
    engine_set(&p);
    note_off_id(12);
    assert(find_voice(12, 0) == 1 && !syn.v[1].held);
    note_on_id(16, 77, 100);
    assert(find_held(16) == 1);
    assert(find_held(13) == 3 && find_held(14) == 0 && find_held(15) == 2);
    /* Free voices come before released ones. */
    tone_patch(&p);
    p.v[RELEASE][0] = 100;
    engine_init(&p);
    note_on_id(20, 60, 100); /* slot 0 held */
    note_on_id(21, 64, 100); /* slot 2 held */
    note_on_id(22, 67, 100); /* slot 1 held */
    tick();
    note_off_id(22); /* slot 1 released, still active */
    assert(find_voice(22, 0) == 1 && !syn.v[1].held);
    note_on_id(23, 72, 100); /* slot 3 is free */
    assert(find_held(23) == 3);
    assert(find_held(20) == 0 && find_held(21) == 2);
    /* Same-key repeated note-on retriggers its own voice, one note-off
     * releases it and leaves no ghost. */
    tone_patch(&p);
    engine_init(&p);
    note_on_id(30, 60, 100);
    ticks(10);
    int slot = find_held(30);
    uint32_t age = syn.v[slot].age;
    assert(engine_count() == 1);
    note_on_id(30, 60, 90);
    assert(engine_count() == 1 && find_held(30) == slot);
    assert(syn.v[slot].age != age);
    note_off_id(30);
    ticks(100);
    assert(engine_count() == 0);
    note_off_id(30);
    assert(engine_count() == 0);
    /* Repeated press/release with the tail finished is a single voice. */
    for (int k = 0; k < 20; k++) {
        note_on_id(31, 64, 100);
        assert(engine_count() == 1);
        ticks(2);
        note_off_id(31);
        ticks(14);
        note_off_id(31);
        assert(engine_count() == 0);
    }
    /* Rapid repeats while tails still ring stay bounded and leave no ghost. */
    for (int k = 0; k < 20; k++) {
        note_on_id(32, 64, 100);
        assert(engine_count() >= 1 && engine_count() <= VOICES);
        tick();
        note_off_id(32);
        tick();
    }
    note_off_id(32);
    ticks(100);
    assert(engine_count() == 0);
    /* Overlapping ids (local keys or two channels) are independent. */
    engine_init(&p);
    note_on_id(1, 60, 100);
    note_on_id(2, 60, 110);
    assert(engine_count() == 2);
    note_off_id(1);
    assert(find_held(2) >= 0);
    note_off_id(999); /* unknown id: no ghost, keeps 2 held */
    assert(find_held(2) >= 0);
    note_off_id(2);
    assert(find_voice(2, 1) < 0);
    ticks(100);
    assert(engine_count() == 0);
    printf("  poly: free > released > held, oldest OK, repeats and overlaps OK\n");
}

static void test_poly_quietest(void)
{
    Patch p;
    tone_patch(&p);
    p.g[STEAL_MODE] = STEAL_QUIETEST;
    p.v[RELEASE][0] = 100;
    engine_init(&p);
    /* Four different velocities spread over the four slots. */
    static const int ids[4] = {1, 2, 3, 4};
    static const int midis[4] = {55, 60, 64, 67};
    static const int vels[4] = {127, 18, 100, 110};
    static const int slots[4] = {0, 2, 1, 3};
    for (int k = 0; k < 4; k++) {
        note_on_id(ids[k], midis[k], vels[k]);
        assert(find_held(ids[k]) == slots[k]);
    }
    ticks(120);
    int quiet = 0;
    for (int k = 1; k < 4; k++)
        if (syn.v[slots[k]].level < syn.v[slots[quiet]].level)
            quiet = k;
    assert(quiet == 1); /* velocity 18 */
    /* The estimator is a recent average, not one sample: the quiet voice
     * has a non-zero recent level, and the loud ones are much higher. */
    assert(syn.v[slots[1]].level > 1e-4f);
    for (int k = 0; k < 4; k++)
        if (k != 1)
            assert(syn.v[slots[k]].level > syn.v[slots[1]].level * 2.f);
    note_on_id(9, 72, 100);
    assert(find_held(9) == slots[1]);
    assert(find_held(ids[0]) == slots[0]);
    assert(find_held(ids[2]) == slots[2]);
    assert(find_held(ids[3]) == slots[3]);
    /* Released priority still wins over the quietest held voice, even
     * when the released voice is louder. */
    note_off_id(ids[0]); /* slot 0, loudest */
    assert(!syn.v[slots[0]].held);
    note_on_id(10, 77, 100);
    assert(find_held(10) == slots[0]);
    assert(find_held(9) == slots[1]);
    /* Tie on the estimated level falls back to age. */
    engine_init(&p);
    note_on_id(20, 60, 100);
    note_on_id(21, 62, 100);
    note_on_id(22, 64, 100);
    note_on_id(23, 65, 100);
    ticks(80);
    for (int i = 0; i < VOICES; i++) {
        syn.v[i].level = syn.v[slots[1]].level;
    }
    note_on_id(24, 67, 100);
    assert(find_held(24) == 0); /* slot 0 is oldest */
    printf("  poly: Quietest uses recent estimated level, released priority\n");
}

static void test_adsr_modes(void)
{
    static const int modes[3] = {ENV_NORMAL, ENV_SNAPPY, ENV_ANALOG};
    static const int attack_x = 45, decay_x = 55, release_x = 50, sustain_x = 40;
    for (int m = 0; m < 3; m++) {
        int mode = modes[m];
        Patch p;
        tone_patch(&p);
        p.g[ENV_MODE] = (int8_t)mode;
        p.v[ATTACK][0] = attack_x;
        p.v[DECAY][0] = decay_x;
        p.v[SUSTAIN][0] = sustain_x;
        p.v[RELEASE][0] = release_x;
        engine_init(&p);
        note_on_id(1, 60, 127);
        /* One control tick floor: the first tick never completes attack. */
        tick();
        float first = syn.v[0].op[0].env;
        assert(first > 0.f && first < 1.f && syn.v[0].op[0].stage == RISE);
        int atk_ticks = 1;
        while (syn.v[0].op[0].stage == RISE && atk_ticks < 400) {
            tick();
            atk_ticks++;
        }
        assert(syn.v[0].op[0].stage == FALL);
        int exp_atk = (int)ceilf(env_time_ms(mode, ENV_STAGE_ATTACK, attack_x) *
                                 ((float)FS / (1000.f * TICK)) - 1e-4f);
        if (mode == ENV_SNAPPY)
            assert(atk_ticks < exp_atk + 2 && atk_ticks > exp_atk - 2);
        else
            assert(atk_ticks == exp_atk || atk_ticks == exp_atk + 1);
        /* Analog attack is rounded: it is above halfway at half its time. */
        float half_atk = -1.f;
        if (mode == ENV_ANALOG) {
            engine_init(&p);
            note_on_id(1, 60, 127);
            int mid = exp_atk / 2;
            ticks(mid);
            half_atk = syn.v[0].op[0].env;
            assert(half_atk > .6f);
            /* Restore a fresh attack-complete state for the decay test. */
            engine_init(&p);
            note_on_id(1, 60, 127);
            while (syn.v[0].op[0].stage == RISE)
                tick();
        }
        /* Measure decay to sustain and its curvature. */
        int dec_ticks = 0;
        float half_env = -1.f;
        int half_tick = -1;
        float want_mid = .01f * sustain_x + (1.f - .01f * sustain_x) * .5f;
        while (syn.v[0].op[0].stage == FALL && dec_ticks < 500) {
            tick();
            dec_ticks++;
            if (half_tick < 0 && syn.v[0].op[0].env <= want_mid) {
                half_tick = dec_ticks;
                half_env = syn.v[0].op[0].env;
            }
        }
        assert(syn.v[0].op[0].stage == HOLD);
        assert(fabsf(syn.v[0].op[0].env - .01f * sustain_x) < 1e-5f);
        int exp_dec = (int)ceilf(env_time_ms(mode, ENV_STAGE_DECAY, decay_x) *
                                 ((float)FS / (1000.f * TICK)) - 1e-4f);
        assert(dec_ticks >= exp_dec - 1 && dec_ticks <= exp_dec + 1);
        if (mode == ENV_NORMAL)
            assert(abs(half_tick - exp_dec / 2) <= 1);
        else
            assert(half_tick < exp_dec * 4 / 10); /* curved/exponential early drop */
        assert(half_env <= want_mid + 1e-5f);
        /* Release reaches exactly zero in a bounded time. */
        note_off_id(1);
        int rel_ticks = 0;
        while (syn.v[0].op[0].env > 0.f && rel_ticks < 500) {
            tick();
            rel_ticks++;
        }
        assert(syn.v[0].op[0].env == 0.f);
        int exp_rel = (int)ceilf(env_time_ms(mode, ENV_STAGE_RELEASE, release_x) *
                                 ((float)FS / (1000.f * TICK)) - 1e-4f);
        assert(rel_ticks >= exp_rel - 1 && rel_ticks <= exp_rel + 1);
        ticks(40);
        assert(engine_count() == 0);
        if (mode == ENV_ANALOG) {
            assert(exp_atk == (int)ceilf(duration_ms(attack_x) * ((float)FS / (1000.f * TICK)) - 1e-4f));
            assert(exp_dec > exp_rel || exp_dec >= exp_rel - 1);
        }
        printf("  env mode %d: attack %d, decay %d, release %d ticks\n",
               mode, atk_ticks, dec_ticks, rel_ticks);
    }
    /* Mode durations order: Snappy faster, Analog decay/release slower. */
    int n_a = env_time_ms(ENV_NORMAL, ENV_STAGE_ATTACK, 50);
    int n_d = env_time_ms(ENV_NORMAL, ENV_STAGE_DECAY, 50);
    int n_r = env_time_ms(ENV_NORMAL, ENV_STAGE_RELEASE, 50);
    assert(env_time_ms(ENV_SNAPPY, ENV_STAGE_ATTACK, 50) < n_a);
    assert(env_time_ms(ENV_SNAPPY, ENV_STAGE_DECAY, 50) < n_d);
    assert(env_time_ms(ENV_SNAPPY, ENV_STAGE_RELEASE, 50) < n_r);
    assert(env_time_ms(ENV_ANALOG, ENV_STAGE_DECAY, 50) > n_d);
    assert(env_time_ms(ENV_ANALOG, ENV_STAGE_RELEASE, 50) > n_r);
    /* Minimum attack (x = 0) still takes at least one tick and never jumps. */
    for (int m = 0; m < 3; m++) {
        Patch p;
        tone_patch(&p);
        p.g[ENV_MODE] = (int8_t)modes[m];
        engine_init(&p);
        note_on_id(1, 60, 127);
        tick();
        assert(syn.v[0].op[0].env > 0.f && syn.v[0].op[0].env < 1.f);
    }
    /* Live envelope mode change stays finite and continuous. */
    Patch p;
    tone_patch(&p);
    p.v[ATTACK][0] = 50;
    p.v[DECAY][0] = 50;
    p.v[SUSTAIN][0] = 50;
    p.v[RELEASE][0] = 50;
    engine_init(&p);
    note_on_id(1, 60, 100);
    ticks(10);
    for (int m = 1; m < 3; m++) {
        p.g[ENV_MODE] = (int8_t)m;
        engine_set(&p);
        float before = syn.v[0].op[0].env;
        tick();
        float after = syn.v[0].op[0].env;
        assert(isfinite(after) && fabsf(after - before) < .2f);
    }
    printf("  env: three modes, deterministic ends and live mode switch OK\n");
}

static void test_mono_and_legato(void)
{
    Patch p;
    tone_patch(&p);
    p.g[PLAY_MODE] = PLAY_MONO;
    p.v[ATTACK][0] = 35;
    p.v[DECAY][0] = 45;
    p.v[SUSTAIN][0] = 60;
    p.v[RELEASE][0] = 45;
    /* Mono from the start is centred (L == R). */
    engine_init(&p);
    note_on_id(1, 60, 100);
    assert(engine_count() == 1);
    for (int t = 0; t < 80; t++) {
        tick();
        for (int j = 0; j < 2 * TICK; j += 2)
            assert(pcm[j] == pcm[j + 1]);
    }
    /* Last-note priority: a new overlapping key retriggers the single voice
     * when Legato is off. */
    int slot = syn.mono_voice;
    float hz_a = syn.v[slot].hz;
    assert(fabsf(hz_a - hz_of(60)) < 1e-4f);
    float env_before = syn.v[slot].op[0].env;
    note_on_id(2, 67, 30);
    assert(engine_count() == 1 && syn.mono_voice == slot);
    assert(syn.v[slot].id == 2 && syn.v[slot].held);
    assert(fabsf(syn.v[slot].hz - hz_of(67)) < 1e-4f);
    assert(syn.v[slot].op[0].env < env_before); /* retriggered */
    assert(syn.v[slot].velocity == 30 / 127.f);
    ticks(20);
    /* Legato OFF: releasing the top retriggers the returned note with its
     * original velocity and keeps an anti-click tail. */
    float env_mid = syn.v[slot].op[0].env;
    uint32_t age_mid = syn.v[slot].age;
    float last_mid = syn.v[slot].last;
    note_off_id(2);
    assert(syn.v[slot].held && syn.v[slot].id == 1);
    assert(fabsf(syn.v[slot].hz - hz_of(60)) < 1e-4f);
    assert(syn.v[slot].velocity == 100 / 127.f);
    assert(syn.v[slot].age != age_mid);
    assert(syn.v[slot].op[0].env == 0.f);
    assert(syn.v[slot].tail == last_mid);
    tick();
    assert(syn.v[slot].op[0].env > 0.f && syn.v[slot].op[0].env < env_mid);
    note_off_id(1);
    assert(!syn.v[slot].held);
    ticks(100);
    assert(engine_count() == 0);
    /* Note stack: A, B, C; releasing the middle B leaves C; releasing C
     * returns to A. */
    engine_init(&p);
    note_on_id(10, 60, 100);
    note_on_id(11, 64, 100);
    note_on_id(12, 67, 100);
    int s = syn.mono_voice;
    assert(syn.v[s].id == 12 && fabsf(syn.v[s].hz - hz_of(67)) < 1e-4f);
    note_off_id(11);
    assert(syn.v[s].held && syn.v[s].id == 12 && fabsf(syn.v[s].hz - hz_of(67)) < 1e-4f);
    note_off_id(12);
    assert(syn.v[s].held && syn.v[s].id == 10 && fabsf(syn.v[s].hz - hz_of(60)) < 1e-4f);
    /* note-off for a note already removed or never held is ignored. */
    note_off_id(11);
    note_off_id(99);
    assert(syn.v[s].held && syn.v[s].id == 10);
    note_off_id(10);
    assert(!syn.v[s].held);
    ticks(100);
    assert(engine_count() == 0);
    note_off_id(10); /* no ghost */
    assert(engine_count() == 0);

    /* Legato on: overlapping notes keep envelope, phase and age; velocity
     * stays from the first held note (clickless); pitch follows the top. */
    p.g[LEGATO] = 1;
    engine_init(&p);
    note_on_id(20, 60, 111);
    ticks(30);
    int ls = syn.mono_voice;
    float e0 = syn.v[ls].op[0].env;
    float ph0 = syn.v[ls].op[0].phase;
    uint32_t age0 = syn.v[ls].age;
    float vel0 = syn.v[ls].velocity;
    note_on_id(21, 72, 30);
    assert(syn.v[ls].age == age0);
    assert(syn.v[ls].velocity == vel0);
    assert(syn.v[ls].op[0].env == e0);
    assert(syn.v[ls].op[0].phase == ph0);
    assert(fabsf(syn.v[ls].hz - hz_of(72)) < 1e-4f);
    tick();
    assert(syn.v[ls].op[0].env > e0 - .1f); /* no retrigger */
    float e_ret = syn.v[ls].op[0].env;
    float ph_ret = syn.v[ls].op[0].phase;
    uint32_t age_ret = syn.v[ls].age;
    note_off_id(21);
    /* Legato ON: returning to the still-held note preserves the tie:
     * envelope, phase and age continue, velocity stays unchanged. */
    assert(syn.v[ls].held && syn.v[ls].id == 20);
    assert(fabsf(syn.v[ls].hz - hz_of(60)) < 1e-4f);
    assert(syn.v[ls].age == age_ret);
    assert(syn.v[ls].op[0].env == e_ret);
    assert(syn.v[ls].op[0].phase == ph_ret);
    assert(syn.v[ls].velocity == vel0);
    tick();
    assert(syn.v[ls].op[0].env > e_ret - .1f); /* no retrigger on return */
    note_off_id(20);
    ticks(100);
    assert(engine_count() == 0);
    printf("  mono: priority, return (legato/retrigger), middle release OK\n");
}

static void test_glide(void)
{
    Patch p;
    tone_patch(&p);
    p.g[PLAY_MODE] = PLAY_MONO;
    p.g[LEGATO] = 1;
    p.g[GLIDE] = 50;
    p.v[ATTACK][0] = 30;
    p.v[DECAY][0] = 45;
    p.v[SUSTAIN][0] = 70;
    p.v[RELEASE][0] = 45;
    int gms = glide_ms(50);
    float gticks = (float)gms * ((float)FS / (1000.f * TICK));
    assert(gms > 1 && gms < 2000 && gticks > 2.f);
    engine_init(&p);
    note_on_id(1, 60, 100);
    int s = syn.mono_voice;
    assert(fabsf(syn.v[s].pitch - 60.f) < 1e-5f);
    assert(fabsf(syn.v[s].hz - hz_of(60)) < 1e-4f);
    /* Overlap C4 -> C5: semitone-linear glide. */
    note_on_id(2, 72, 100);
    assert(syn.v[s].gliding);
    assert(fabsf(syn.v[s].pitch - 60.f) < 1e-4f);
    int half = (int)(gticks * .5f);
    for (int t = 0; t < half; t++)
        tick();
    float mid = syn.v[s].pitch;
    assert(mid > 65.2f && mid < 66.8f); /* midpoint in semitones */
    assert(fabsf(mid - (60.f + 12.f * (float)half / gticks)) < .15f);
    assert(fabsf(syn.v[s].hz - 440.f * fm_exp2f((mid - 69.f) / 12.f)) < .01f);
    /* Linear in Hz would be near 392 Hz (semitone ~69); check we are near
     * the semitone midpoint ~370 Hz. */
    assert(syn.v[s].hz > 360.f && syn.v[s].hz < 380.f);
    int guard = 0;
    while (syn.v[s].gliding && guard++ < 400)
        tick();
    assert(!syn.v[s].gliding && guard < 400);
    assert(fabsf(syn.v[s].pitch - 72.f) < 1e-4f);
    assert(fabsf(syn.v[s].hz - hz_of(72)) < 1e-4f);
    /* Return to the held note glides back from the current pitch. */
    note_off_id(2);
    assert(syn.v[s].id == 1 && syn.v[s].gliding);
    assert(syn.v[s].pitch > 71.9f);
    guard = 0;
    while (syn.v[s].gliding && guard++ < 400)
        tick();
    assert(!syn.v[s].gliding && fabsf(syn.v[s].pitch - 60.f) < 1e-4f);
    assert(fabsf(syn.v[s].hz - hz_of(60)) < 1e-4f);
    /* New glide starts from the current intermediate pitch. */
    note_on_id(3, 72, 100);
    ticks((int)(gticks * .25f));
    float partial = syn.v[s].pitch;
    assert(partial > 61.f && partial < 70.f);
    note_on_id(4, 48, 100); /* target below, from partial */
    assert(syn.v[s].gliding && fabsf(syn.v[s].pitch - partial) < .1f);
    guard = 0;
    while (syn.v[s].gliding && guard++ < 500)
        tick();
    assert(fabsf(syn.v[s].pitch - 48.f) < 1e-4f);
    /* No glide on a fresh note after silence, even if the old tail rings. */
    note_off_id(3);
    note_off_id(4);
    note_off_id(1);
    ticks(2);
    note_on_id(5, 67, 100);
    assert(!syn.v[s].gliding && fabsf(syn.v[s].pitch - 67.f) < 1e-4f);
    assert(fabsf(syn.v[s].hz - hz_of(67)) < 1e-4f);
    /* Glide off snaps immediately. */
    p.g[GLIDE] = 0;
    engine_set(&p);
    note_on_id(6, 79, 100);
    assert(!syn.v[s].gliding && fabsf(syn.v[s].pitch - 79.f) < 1e-4f);
    assert(fabsf(syn.v[s].hz - hz_of(79)) < 1e-4f);
    /* Legato off with overlap still glides when Glide is on: it retriggers
     * the envelope but starts from the previous sounding pitch. */
    p.g[LEGATO] = 0;
    p.g[GLIDE] = 50;
    engine_set(&p);
    note_on_id(7, 60, 100);
    ticks(2);
    int ps = syn.mono_voice;
    float before = syn.v[ps].pitch;
    assert(before > 70.f);
    note_on_id(8, 72, 100);
    assert(syn.v[ps].gliding && fabsf(syn.v[ps].pitch - before) < 1.f);
    guard = 0;
    while (syn.v[ps].gliding && guard++ < 400)
        tick();
    assert(fabsf(syn.v[ps].pitch - 72.f) < 1e-4f);
    /* Legato OFF return: retrigger with the returned note's original
     * velocity, glide from the current pitch and keep the anti-click tail. */
    engine_init(&p);
    note_on_id(1, 60, 100);
    ticks(5);
    note_on_id(2, 72, 30);
    ticks(10);
    float cur = syn.v[ps].pitch;
    float last_before = syn.v[ps].last;
    uint32_t age_before = syn.v[ps].age;
    assert(cur > 60.f && cur < 63.f);
    note_off_id(2);
    assert(syn.v[ps].held && syn.v[ps].id == 1);
    assert(syn.v[ps].velocity == 100 / 127.f);
    assert(syn.v[ps].age != age_before);
    assert(syn.v[ps].op[0].env == 0.f);
    assert(syn.v[ps].tail == last_before);
    assert(syn.v[ps].gliding && fabsf(syn.v[ps].pitch - cur) < .01f);
    guard = 0;
    while (syn.v[ps].gliding && guard++ < 400)
        tick();
    assert(!syn.v[ps].gliding && fabsf(syn.v[ps].pitch - 60.f) < 1e-4f);
    assert(fabsf(syn.v[ps].hz - hz_of(60)) < 1e-4f);

    /* Glide=100 (2000 ms): retarget after one tick of a semitone move gives
     * a sub-ulp step. Fixed-start interpolation must still finish on time
     * (no stalled pitch) and land exactly on the target. */
    p.g[LEGATO] = 1;
    p.g[GLIDE] = 100;
    engine_set(&p);
    assert(glide_ms(100) == 2000);
    float len100 = (float)glide_ms(100) * ((float)FS / (1000.f * TICK));
    int exp100 = (int)ceilf(len100);
    engine_init(&p);
    note_on_id(1, 72, 100);
    ticks(2);
    int hs = syn.mono_voice;
    note_on_id(2, 73, 100);
    assert(syn.v[hs].gliding);
    tick();
    float after1 = syn.v[hs].pitch;
    assert(after1 > 72.f && after1 < 72.01f);
    note_off_id(2); /* return to 72 after just one glide tick */
    assert(syn.v[hs].id == 1 && syn.v[hs].gliding);
    assert(fabsf(syn.v[hs].pitch - after1) < 1e-6f);
    guard = 0;
    while (syn.v[hs].gliding && guard++ < exp100 + 4)
        tick();
    assert(!syn.v[hs].gliding); /* no stalled sub-ulp step */
    assert(guard >= exp100 - 1 && guard <= exp100 + 1);
    assert(syn.v[hs].pitch == 72.f);
    assert(fabsf(syn.v[hs].hz - hz_of(72)) < 1e-4f);
    /* Mid-glide retarget from a larger move also ends exactly. */
    note_on_id(3, 84, 100);
    ticks(100);
    float mid_rt = syn.v[hs].pitch;
    assert(mid_rt > 72.2f && mid_rt < 73.f);
    note_on_id(4, 48, 100);
    assert(syn.v[hs].gliding && fabsf(syn.v[hs].pitch - mid_rt) < .01f);
    guard = 0;
    while (syn.v[hs].gliding && guard++ < exp100 + 4)
        tick();
    assert(!syn.v[hs].gliding && guard >= exp100 - 1 && guard <= exp100 + 1);
    assert(syn.v[hs].pitch == 48.f);
    assert(fabsf(syn.v[hs].hz - hz_of(48)) < 1e-4f);
    printf("  glide: %d ms at Glide 50, semitone-linear, legato return and 2 s precision OK\n", gms);
}

static void test_mode_changes_and_panic(void)
{
    Patch p;
    tone_patch(&p);
    p.v[ATTACK][0] = 20;
    p.v[DECAY][0] = 30;
    p.v[SUSTAIN][0] = 70;
    p.v[RELEASE][0] = 35;
    /* Poly -> Mono with four held notes: newest keeps sounding, older ones
     * release, and releasing down the stack returns through them. */
    engine_init(&p);
    for (int k = 0; k < 4; k++)
        note_on_id(10 + k, 60 + k * 4, 100);
    ticks(30);
    assert(engine_count() == 4);
    p.g[PLAY_MODE] = PLAY_MONO;
    engine_set(&p);
    /* Mode applies on the next engine call/render; measure smoothness. */
    engine_render(pcm, TICK, 4096);
    check_pcm(pcm, TICK);
    int held_count = 0, s = -1;
    for (int i = 0; i < VOICES; i++)
        if (syn.v[i].active && syn.v[i].held) {
            held_count++;
            s = i;
        }
    assert(held_count == 1 && s == 3); /* newest = id 13, slot 3 */
    assert(syn.mono_count == 4);
    assert(syn.v[s].id == 13 && fabsf(syn.v[s].hz - hz_of(72)) < 1e-4f);
    assert(engine_count() >= 1 && engine_count() <= 4);
    for (int k = 0; k < 4; k++)
        assert(syn.mono[k].id == 10 + k);
    /* Releasing the newest one returns through 12, 11, 10 without retrigger. */
    for (int k = 3; k >= 0; k--) {
        int id = 10 + k;
        assert(find_held(id) == s);
        note_off_id(id);
        if (k > 0) {
            assert(find_held(10 + k - 1) == s);
            assert(fabsf(syn.v[s].hz - hz_of(60 + (k - 1) * 4)) < 1e-4f);
            assert(syn.v[s].held);
        } else {
            assert(!syn.v[s].held);
        }
        tick();
        check_pcm(pcm, TICK);
    }
    ticks(140);
    assert(engine_count() == 0);
    /* Mono -> Poly: only the sounding top stays held in poly; dropped stack
     * notes never come back as ghosts. */
    engine_init(&p);
    p.g[PLAY_MODE] = PLAY_MONO;
    engine_set(&p);
    note_on_id(1, 60, 100);
    note_on_id(2, 67, 100);
    int ms = syn.mono_voice;
    assert(find_held(2) == ms && syn.mono_count == 2);
    p.g[PLAY_MODE] = PLAY_POLY;
    engine_set(&p);
    tick();
    assert(syn.mono_count == 0 && syn.play_mode == PLAY_POLY);
    assert(find_held(2) == ms);
    assert(find_held(1) < 0);
    note_on_id(3, 72, 100);
    assert(find_held(3) >= 0 && find_held(3) != ms);
    note_off_id(2);
    assert(find_held(2) < 0 && find_held(3) >= 0);
    note_off_id(1); /* stale mono stack note: ignored */
    assert(find_held(3) >= 0);
    note_off_id(3);
    ticks(140);
    assert(engine_count() == 0);
    /* CC120, CC123 and panic stop every voice and clear the mono stack. */
    for (int kind = 0; kind < 3; kind++) {
        Patch q = p;
        tone_patch(&q);
        q.g[PLAY_MODE] = PLAY_MONO;
        q.g[LEGATO] = 1;
        q.g[GLIDE] = 50;
        q.v[RELEASE][0] = 80;
        engine_init(&q);
        note_on_id(1, 60, 100);
        note_on_id(2, 64, 100);
        note_on_id(3, 67, 100);
        ticks(10);
        assert(engine_count() == 1 && syn.mono_count == 3);
        if (kind == 0)
            engine_midi(packet(0xB0, 120, 0));
        else if (kind == 1)
            engine_midi(packet(0xB1, 123, 0));
        else
            engine_stop();
        assert(engine_count() == 0 && syn.mono_count == 0);
        ticks(2);
        for (int j = 0; j < 2 * TICK; j++)
            assert(pcm[j] == 0);
        note_off_id(1);
        note_off_id(2);
        note_off_id(3);
        ticks(10);
        assert(engine_count() == 0);
        /* New notes work immediately after panic, without old glide. */
        note_on_id(4, 72, 100);
        assert(engine_count() == 1 && find_held(4) == syn.mono_voice);
        assert(!syn.v[syn.mono_voice].gliding);
        assert(fabsf(syn.v[syn.mono_voice].hz - hz_of(72)) < 1e-4f);
        engine_stop();
    }
    /* CC64 is a modulation source, not a sustain pedal: note-off releases. */
    Patch sus;
    tone_patch(&sus);
    sus.v[RELEASE][0] = 0;
    engine_init(&sus);
    engine_midi(packet(0xB0, 64, 127));
    note_on_id(1, 60, 100);
    note_off_id(1);
    ticks(100);
    assert(engine_count() == 0);
    printf("  mode changes, CC120/123/panic and no-sustain CC64 OK\n");
}

static void test_stereo(void)
{
    Patch p;
    tone_patch(&p);
    /* Spread 0: left and right are bit-identical for poly chords. */
    engine_init(&p);
    note_on_id(1, 60, 100);
    note_on_id(2, 64, 90);
    note_on_id(3, 67, 80);
    note_on_id(4, 72, 110);
    for (int t = 0; t < 120; t++) {
        tick();
        for (int j = 0; j < 2 * TICK; j += 2)
            assert(pcm[j] == pcm[j + 1]);
    }
    /* Single note: spread 100 keeps the same left waveform (no delay,
     * no phase inversion) and sends nothing to the right. */
    int32_t *mono = malloc(sizeof(int32_t) * 2 * TICK * 60);
    int32_t *wide = malloc(sizeof(int32_t) * 2 * TICK * 60);
    assert(mono && wide);
    engine_init(&p);
    note_on_id(1, 60, 100);
    for (int t = 0; t < 60; t++) {
        tick();
        memcpy(mono + t * 2 * TICK, pcm, sizeof(int32_t) * 2 * TICK);
    }
    Patch w = p;
    w.g[SPREAD] = 100;
    engine_init(&w);
    note_on_id(1, 60, 100);
    for (int t = 0; t < 60; t++) {
        tick();
        memcpy(wide + t * 2 * TICK, pcm, sizeof(int32_t) * 2 * TICK);
        for (int j = 0; j < 2 * TICK; j += 2) {
            assert(pcm[j] == mono[t * 2 * TICK + j]); /* left identical */
            assert(pcm[j + 1] == 0);                  /* hard left */
        }
    }
    free(mono);
    free(wide);
    /* Two different notes land on opposite sides, balanced, and each side
     * equals the isolated voice (constant gain 1, no delay/inversion). */
    engine_init(&w);
    note_on_id(1, 60, 100);
    note_on_id(2, 67, 100);
    assert(syn.v[0].slot == 0 && syn.v[2].slot == 2);
    ticks(4);
    assert(fabsf(syn.v[0].pan + 1.f) < 1e-4f && fabsf(syn.v[2].pan - 1.f) < 1e-4f);
    int64_t el = 0, er = 0;
    int diff = 0;
    for (int t = 0; t < 160; t++) {
        tick();
        for (int j = 0; j < 2 * TICK; j += 2) {
            el += (int64_t)pcm[j] * pcm[j];
            er += (int64_t)pcm[j + 1] * pcm[j + 1];
            if (pcm[j] != pcm[j + 1])
                diff = 1;
        }
    }
    assert(el > 0 && er > 0 && diff);
    assert(el > er * .9 && el < er * 1.1);
    /* Four voices: two per side, symmetric inner/outer positions, stable
     * during the note and while other notes are added/released. */
    engine_init(&w);
    for (int k = 0; k < 4; k++)
        note_on_id(10 + k, 55 + k * 5, 100);
    ticks(60);
    static const int slots[4] = {0, 2, 1, 3};
    static const float pans[4] = {-1.f, 1.f, -1.f / 3.f, 1.f / 3.f};
    for (int k = 0; k < 4; k++)
        assert(fabsf(syn.v[slots[k]].pan - pans[k]) < 1e-4f);
    float held_pan = syn.v[0].pan;
    note_off_id(11); /* slot 2 releases; others' positions do not move */
    ticks(4);
    assert(fabsf(syn.v[0].pan - held_pan) < 1e-6f);
    note_on_id(20, 76, 100); /* reuses released slot 2, same position */
    ticks(30);
    assert(fabsf(syn.v[2].pan - 1.f) < 1e-4f);
    int64_t l4 = 0, r4 = 0;
    for (int t = 0; t < 120; t++) {
        tick();
        for (int j = 0; j < 2 * TICK; j += 2) {
            l4 += (int64_t)pcm[j] * pcm[j];
            r4 += (int64_t)pcm[j + 1] * pcm[j + 1];
        }
    }
    assert(l4 > r4 * .85 && l4 < r4 * 1.15);
    /* Changing Spread smoothly moves the image, without a step; back to
     * zero restores L == R bit-for-bit. Compare the largest per-channel
     * sample step during the pan move with the steady oscillator slope. */
    int steady = 0;
    int32_t pl = 0, pr = 0;
    int have = 0;
    for (int t = 0; t < 20; t++) {
        tick();
        for (int j = 0; j < 2 * TICK; j += 2) {
            if (have) {
                int dl = abs(pcm[j] - pl), dr = abs(pcm[j + 1] - pr);
                if (dl > steady)
                    steady = dl;
                if (dr > steady)
                    steady = dr;
            }
            pl = pcm[j];
            pr = pcm[j + 1];
            have = 1;
        }
    }
    assert(steady > 0);
    w.g[SPREAD] = 0;
    engine_set(&w);
    int maxstep = 0;
    for (int t = 0; t < 80; t++) {
        tick();
        for (int j = 0; j < 2 * TICK; j += 2) {
            int dl = abs(pcm[j] - pl), dr = abs(pcm[j + 1] - pr);
            if (dl > maxstep)
                maxstep = dl;
            if (dr > maxstep)
                maxstep = dr;
            pl = pcm[j];
            pr = pcm[j + 1];
        }
    }
    printf("  spread pan move max step %d (steady %d)\n", maxstep, steady);
    assert(maxstep <= steady * 2 + 5000); /* smooth pan, no hard channel jump */
    /* Once the centre move has settled, the raw buses are identical; the
     * per-channel DC blockers then decay to exact L == R. */
    int eq = 0;
    for (int t = 0; t < 400 && !eq; t++) {
        tick();
#ifdef PLAT_HOST
        for (int j = 0; j < TICK; j++)
            assert(host_bus[j] == host_bus_r[j]);
#endif
        eq = 1;
        for (int j = 0; j < 2 * TICK; j += 2)
            if (pcm[j] != pcm[j + 1]) {
                eq = 0;
                break;
            }
    }
    assert(eq);
    /* Mono stays centred even with Spread 100. */
    Patch m = w;
    m.g[PLAY_MODE] = PLAY_MONO;
    m.g[SPREAD] = 100;
    engine_init(&m);
    note_on_id(1, 60, 100);
    note_on_id(2, 67, 100);
    for (int t = 0; t < 120; t++) {
        tick();
        for (int j = 0; j < 2 * TICK; j += 2)
            assert(pcm[j] == pcm[j + 1]);
    }
    note_off_id(2);
    for (int t = 0; t < 120; t++) {
        tick();
        for (int j = 0; j < 2 * TICK; j += 2)
            assert(pcm[j] == pcm[j + 1]);
    }
    /* Poly (spread 100) -> Mono centres the retained voice smoothly. */
    w.g[SPREAD] = 100;
    engine_init(&w);
    note_on_id(1, 60, 100);
    ticks(20);
    assert(syn.v[0].pan < -.9f);
    Patch tomono = w;
    tomono.g[PLAY_MODE] = PLAY_MONO;
    engine_set(&tomono);
    tick();
    assert(syn.v[0].pan < 0.f && syn.v[0].pan > -1.f); /* moving, no jump */
    ticks(80);
    assert(syn.v[0].pan == 0.f);
    eq = 0;
    for (int t = 0; t < 400 && !eq; t++) {
        tick();
#ifdef PLAT_HOST
        for (int j = 0; j < TICK; j++)
            assert(host_bus[j] == host_bus_r[j]);
#endif
        eq = 1;
        for (int j = 0; j < 2 * TICK; j += 2)
            if (pcm[j] != pcm[j + 1]) {
                eq = 0;
                break;
            }
    }
    assert(eq);
    printf("  stereo: L==R at 0, balanced poly spread, stable positions, mono centred\n");
}

static void test_spread_detached(void)
{
    Patch p;
    tone_patch(&p);
    p.g[SPREAD] = 100;
    engine_init(&p);
    int64_t total_l = 0, total_r = 0;
    /* Detached notes: with stereo spread on, successive independent
     * phrases alternate their left/right preference instead of always
     * falling back to slot 0. Each note keeps a stable pan while held. */
    for (int k = 0; k < 8; k++) {
        note_on_id(1, 60 + (k % 5) * 2, 100);
        int slot = find_held(1);
        int want_slot = (k & 1) ? 2 : 0; /* freed voices: outer L/R alternate */
        assert(slot == want_slot);
        float pan = syn.v[slot].pan;
        assert(fabsf(pan - ((k & 1) ? 1.f : -1.f)) < 1e-4f);
        int64_t el = 0, er = 0;
        for (int t = 0; t < 30; t++) {
            tick();
            assert(fabsf(syn.v[slot].pan - pan) < 1e-7f); /* stable during note */
            for (int j = 0; j < 2 * TICK; j += 2) {
                el += (int64_t)pcm[j] * pcm[j];
                er += (int64_t)pcm[j + 1] * pcm[j + 1];
            }
        }
        if (k & 1)
            assert(er > el * 9);
        else
            assert(el > er * 9);
        total_l += el;
        total_r += er;
        note_off_id(1);
        ticks(80); /* release tail and per-channel DC blocker settle */
        assert(engine_count() == 0);
    }
    assert(total_l > total_r * .9 && total_l < total_r * 1.1);
    /* Overlapping pairs stay balanced one per side, whichever side the
     * phrase started on (here the 8 detached phrases left turn = 0). */
    for (int pair = 0; pair < 2; pair++) {
        int id0 = 10 + pair * 10, id1 = id0 + 1;
        note_on_id(id0, 60 + pair * 2, 100);
        note_on_id(id1, 67 + pair * 2, 100);
        int s0 = find_held(id0), s1 = find_held(id1);
        int want0 = pair ? 2 : 0, want1 = pair ? 0 : 2;
        assert(s0 == want0 && s1 == want1);
        float p0 = syn.v[s0].pan, p1 = syn.v[s1].pan;
        assert(fabsf(p0 + p1) < 1e-6f && fabsf(p0) > .99f);
        int64_t el = 0, er = 0;
        for (int t = 0; t < 30; t++) {
            tick();
            assert(syn.v[s0].pan == p0 && syn.v[s1].pan == p1);
            for (int j = 0; j < 2 * TICK; j += 2) {
                el += (int64_t)pcm[j] * pcm[j];
                er += (int64_t)pcm[j + 1] * pcm[j + 1];
            }
        }
        assert(el > 0 && er > 0 && el > er * .85 && el < er * 1.15);
        note_off_id(id0);
        note_off_id(id1);
        ticks(80);
        assert(engine_count() == 0);
    }
    /* Neutral spread keeps the v1 order untouched: every detached note
     * still uses slot 0 and both channels stay identical. */
    Patch neutral = p;
    neutral.g[SPREAD] = 0;
    engine_init(&neutral);
    for (int k = 0; k < 4; k++) {
        note_on_id(1, 60 + k * 2, 100);
        assert(find_held(1) == 0);
        for (int t = 0; t < 20; t++) {
            tick();
            for (int j = 0; j < 2 * TICK; j += 2)
                assert(pcm[j] == pcm[j + 1]);
        }
        note_off_id(1);
        ticks(40);
        assert(engine_count() == 0);
    }
    printf("  spread: detached phrases alternate L/R, pairs balanced, neutral order intact\n");
}

static void test_stereo_tails_and_extremes(void)
{
    /* Voice steal with a resonant filter and stereo spread: the stolen
     * slot keeps its position, the old filter state is not transferred,
     * the tail is smoothed and the output remains in the 24-bit range. */
    Patch p;
    tone_patch(&p);
    p.v[ATTACK][0] = 10;
    p.v[DECAY][0] = 30;
    p.v[SUSTAIN][0] = 80;
    p.v[RELEASE][0] = 40;
    p.g[SPREAD] = 100;
    p.g[FILTER_ON] = 1;
    p.g[FILTER_MODEL] = FILTER_LADDER;
    p.g[CUTOFF] = 45;
    p.g[RESONANCE] = 70;
    p.g[DRIVE] = 30;
    engine_init(&p);
    note_on_id(1, 55, 110);
    ticks(120);
    int32_t prevL = 0, prevR = 0;
    int maxstep = 0;
    for (int k = 2; k <= 4; k++) {
        note_on_id(k, 50 + k * 5, 100 + k);
        for (int t = 0; t < 6; t++) {
            tick();
            for (int j = 0; j < 2 * TICK; j += 2) {
                int dl = abs(pcm[j] - prevL), dr = abs(pcm[j + 1] - prevR);
                if (dl > maxstep)
                    maxstep = dl;
                if (dr > maxstep)
                    maxstep = dr;
                prevL = pcm[j];
                prevR = pcm[j + 1];
            }
        }
    }
    /* Four voices active: steal the oldest (slot 0, left) then the next
     * oldest (slot 2, right). Each starts with cleared filter states and
     * keeps the slot's stable pan; the tail smooths the handover. */
    float pan_left = syn.v[0].pan, pan_right = syn.v[2].pan;
    assert(pan_left < -.9f && pan_right > .9f);
    note_on_id(5, 75, 105);
    int nv = find_held(5);
    assert(nv == 0);
    assert(fabsf(syn.v[nv].pan - pan_left) < 1e-4f);
    assert(syn.v[nv].filter.z[0] == 0.f && syn.v[nv].filter.z[1] == 0.f &&
           syn.v[nv].filter.z[2] == 0.f && syn.v[nv].filter.z[3] == 0.f);
    for (int t = 0; t < 6; t++) {
        tick();
        for (int j = 0; j < 2 * TICK; j += 2) {
            int dl = abs(pcm[j] - prevL), dr = abs(pcm[j + 1] - prevR);
            if (dl > maxstep)
                maxstep = dl;
            if (dr > maxstep)
                maxstep = dr;
            prevL = pcm[j];
            prevR = pcm[j + 1];
        }
    }
    note_on_id(6, 80, 100);
    nv = find_held(6);
    assert(nv == 2);
    assert(fabsf(syn.v[nv].pan - pan_right) < 1e-4f);
    assert(syn.v[nv].filter.z[0] == 0.f && syn.v[nv].filter.z[1] == 0.f &&
           syn.v[nv].filter.z[2] == 0.f && syn.v[nv].filter.z[3] == 0.f);
    assert(engine_count() == 4);
    assert(maxstep < 1200000);
    /* Release everything: bounded filter tail and exact silence on both
     * channels, including the second core's private bus. */
    for (int k = 2; k <= 6; k++)
        note_off_id(k);
    int guard = 0;
    while (engine_count() && guard++ < FILTER_TAIL_MAX_TICKS + 300) {
        tick();
    }
    assert(engine_count() == 0 && guard <= FILTER_TAIL_MAX_TICKS + 20);
    ticks(300);
    for (int t = 0; t < 20; t++) {
        tick();
        for (int j = 0; j < 2 * TICK; j++)
            assert(pcm[j] == 0);
    }
    /* Four voices, both ADSR curves, spread, glide and steals: finite and
     * bounded throughout. */
    for (int mode = 1; mode <= 2; mode++) {
        Patch q;
        tone_patch(&q);
        q.g[ENV_MODE] = (int8_t)mode;
        q.g[SPREAD] = 100;
        q.g[PLAY_MODE] = PLAY_MONO;
        q.g[LEGATO] = 1;
        q.g[GLIDE] = 60;
        q.v[ATTACK][0] = 30;
        q.v[DECAY][0] = 50;
        q.v[SUSTAIN][0] = 55;
        q.v[RELEASE][0] = 45;
        engine_init(&q);
        for (int step = 0; step < 2000; step++) {
            if ((step % 37) == 0)
                note_on_id(100 + (step % 11), 40 + (step * 7) % 48, 30 + (step * 13) % 98);
            if ((step % 53) == 0)
                note_off_id(100 + ((step + 5) % 11));
            if ((step % 97) == 0) {
                q.g[PLAY_MODE] = (step & 1) ? PLAY_MONO : PLAY_POLY;
                q.g[ENV_MODE] = (int8_t)(1 + (step % 2));
                engine_set(&q);
            }
            if ((step % 211) == 0)
                engine_midi(packet(0xB0, (step & 1) ? 120 : 123, 0));
            tick();
        }
        engine_stop();
        ticks(60);
        for (int j = 0; j < 2 * TICK; j++)
            assert(pcm[j] == 0);
    }
    printf("  stereo: steal tail, filter tail silence, mode extremes finite 24-bit\n");
}

#if FM1B_CPU2
static void cpu2_scenario(const Patch *p, int32_t *out, int ticks_n)
{
    engine_init(p);
    engine_midi(packet(0x90, 48, 100));
    engine_midi(packet(0x90, 55, 90));
    engine_midi(packet(0x90, 63, 105));
    engine_midi(packet(0x90, 70, 80));
    for (int t = 0; t < ticks_n; t++) {
        engine_render(pcm, TICK, 4096);
        check_pcm(pcm, TICK);
        memcpy(out + t * 2 * TICK, pcm, sizeof(int32_t) * 2 * TICK);
    }
}
static void test_cpu2_buses(void)
{
    Patch p;
    tone_patch(&p);
    p.g[SPREAD] = 100;
    p.g[FILTER_ON] = 1;
    p.g[FILTER_MODEL] = FILTER_K35;
    p.g[CUTOFF] = 50;
    p.g[RESONANCE] = 40;
    p.v[ATTACK][0] = 10;
    p.v[DECAY][0] = 30;
    p.v[RELEASE][0] = 40;
    const int N = 120;
    int32_t *ref = malloc(sizeof(int32_t) * 2 * TICK * N);
    int32_t *split = malloc(sizeof(int32_t) * 2 * TICK * N);
    int32_t *fall = malloc(sizeof(int32_t) * 2 * TICK * N);
    assert(ref && split && fall);
    /* Disabled work is done locally (4 voices in the main range). */
    c2_on = 0;
    c2_accept = 1;
    c2_fail_wait = 0;
    c2_corrupt = 0;
    c2_runs = c2_waits = 0;
    cpu2_scenario(&p, ref, N);
    assert(c2_runs == 0);
    /* Split path: voices 2 and 3 run in the worker with private stereo
     * buses; the result is identical within float merge rounding. */
    c2_on = 1;
    c2_runs = c2_waits = 0;
    cpu2_scenario(&p, split, N);
    assert(c2_runs >= N && c2_waits >= N);
    int maxdiff = 0;
    for (int i = 0; i < 2 * TICK * N; i++) {
        int d = abs(ref[i] - split[i]);
        if (d > maxdiff)
            maxdiff = d;
    }
    assert(maxdiff <= 2);
    /* Fallback: a dropped/late job may leave the worker copy corrupted;
     * the engine must restore states from the committed voices, recompute
     * locally, and produce the exact split-path output. */
    c2_on = 1;
    c2_accept = 1;
    c2_fail_wait = 1;
    c2_corrupt = 1;
    c2_runs = c2_waits = 0;
    cpu2_scenario(&p, fall, N);
    assert(c2_runs >= N && c2_waits >= N);
    assert(memcmp(split, fall, sizeof(int32_t) * 2 * TICK * N) == 0);
    /* Refused job (run returns 0) also falls back to local work. */
    c2_fail_wait = 0;
    c2_corrupt = 0;
    c2_accept = 0;
    c2_runs = c2_waits = 0;
    int32_t *refused = malloc(sizeof(int32_t) * 2 * TICK * N);
    assert(refused);
    cpu2_scenario(&p, refused, N);
    assert(c2_runs >= N && c2_waits == 0);
    assert(memcmp(ref, refused, sizeof(int32_t) * 2 * TICK * N) == 0);
    /* Mono only uses the main slot, so the worker is not started. */
    Patch m = p;
    m.g[PLAY_MODE] = PLAY_MONO;
    c2_on = 1;
    c2_accept = 1;
    engine_init(&m);
    engine_midi(packet(0x90, 60, 100));
    c2_runs = 0;
    ticks(10);
    assert(c2_runs == 0);
    free(ref);
    free(split);
    free(fall);
    free(refused);
    printf("  CPU2: private stereo buses, exact fallback, mono stays on core 0 (max %.0f PCM diff)\n",
           (double)maxdiff);
}
#endif

int main(void)
{
    printf("Lot 4 play/stereo tests:\n");
    test_conversions();
    test_poly_allocation();
    test_poly_quietest();
    test_adsr_modes();
    test_mono_and_legato();
    test_glide();
    test_mode_changes_and_panic();
    test_stereo();
    test_spread_detached();
    test_stereo_tails_and_extremes();
#if FM1B_CPU2
    test_cpu2_buses();
#else
    printf("  CPU2 build path not compiled in this test binary\n");
#endif
    printf("OK. Engine %zu B, voice %zu B\n", sizeof syn, sizeof(Voice));
    return 0;
}
