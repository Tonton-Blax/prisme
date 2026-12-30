/* P2.2 — production ENV Velocity, Key Follow and Amp Velocity DSP tests. */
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
        syn.resp[2].env_gain[0] = 99.f;
        syn.resp[3].amp_gain = 88.f;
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
        p->v[INDEX][i] = 0;
        p->v[AMOUNT][i] = 0;
        p->v[DEPTH][i] = 0;
        p->v[PM_SRC][i] = NONE;
        p->v[PD_SRC][i] = NONE;
        p->v[PM_MOD_SRC][i] = NONE;
        p->v[PM_MOD][i] = 0;
        p->v[RATIO][i] = 3;
        p->v[FINE][i] = 0;
        p->v[MIX][i] = i == 0 ? 100 : 0;
        p->v[ATTACK][i] = 40;
        p->v[DECAY][i] = 45;
        p->v[SUSTAIN][i] = 40;
        p->v[RELEASE][i] = 50;
    }
    p->g[FILTER_ON] = 0;
    p->g[PLAY_MODE] = PLAY_POLY;
}

static void test_gain_laws(void)
{
    static const float vs[] = {0.f, .25f, .5f, 1.f};
    static const float ss[] = {-1.f, -.5f, 0.f, .5f, 1.f};
    for (unsigned j = 0; j < sizeof ss / sizeof *ss; j++)
        for (unsigned k = 0; k < sizeof vs / sizeof *vs; k++) {
            float s = ss[j], v = vs[k];
            float want = s > 0.f ? 1.f + s * (v - 1.f) : s < 0.f ? 1.f + s * v : 1.f;
            float got = response_gain(s, v);
            assert(fabsf(got - want) < 1e-6f && got >= 0.f && got <= 1.f);
        }
    assert(response_gain(1.f, .37f) == .37f);
    assert(response_gain(-1.f, .37f) == 1.f - .37f);
    assert(response_gain(0.f, .37f) == 1.f);
    assert(response_key_scale(0.f, 1.f) == 1.f);
    assert(response_key_scale(0.f, -1.f) == 1.f);
    assert(fabsf(response_key_scale(12.f, 1.f) - .5f) < 1e-6f);
    assert(fabsf(response_key_scale(12.f, -1.f) - 2.f) < 1e-6f);
    assert(fabsf(response_key_scale(-12.f, 1.f) - 2.f) < 1e-6f);
    assert(response_key_scale(96.f, 1.f) >= 1.f / 256.f - 1e-6f);
    assert(response_key_scale(96.f, 1.f) <= 1.f);
    assert(response_key_scale(-96.f, 1.f) <= 256.f + 1e-4f);
    assert(response_key_scale(-96.f, 1.f) >= 1.f);
    printf("  response laws: signed velocity gains and bounded C4/C5/key scales OK\n");
}

static void test_envelope_output_and_routes(void)
{
    static const int sens[] = {-100, -50, 0, 50, 100};
    for (unsigned k = 0; k < sizeof sens / sizeof *sens; k++) {
        PatchV4 p;
        carrier(&p);
        p.v[ATTACK][0] = 40;
        p.env_vel[0] = (int8_t)sens[k];
        engine_init_v4(&p);
        engine_note(1, 60, 64);
        tick();
        int slot = voice_slot(1);
        assert(slot >= 0);
        Voice *v = &syn.v[slot];
        Response *r = &syn.resp[slot];
        float velocity = 64 / 127.f;
        float want = response_gain(sens[k] * .01f, velocity);
        float raw = v->op[0].env;
        assert(fabsf(r->env_gain[0] - want) < 1e-6f);
        assert(fabsf(r->env_out[0] - raw * want) < 1e-6f);
        assert(fabsf(route_src_val(E1, v) - r->env_out[0]) < 1e-6f);
        assert(fabsf(cut_source_end(E1, v) - r->env_out[0]) < 1e-6f);
        assert(fabsf(route_src_val(VEL, v) - velocity) < 1e-6f);
        if (sens[k] == 0)
            assert(r->env_out[0] == raw); /* exact neutral, not approximate */
    }

    /* Actual post-operator bus ratio: the common legacy Amp Velocity cancels,
     * leaving exactly one ENV Velocity gain, not a second gain on E routes. */
    static float neutral[TICK], scaled[TICK];
    PatchV4 p;
    carrier(&p);
    p.g[PLAY_MODE] = PLAY_MONO;
    p.v[ATTACK][0] = p.v[DECAY][0] = 0;
    p.v[SUSTAIN][0] = 100;
    engine_init_v4(&p);
    engine_note(1, 60, 64);
    ticks(4);
    memcpy(neutral, host_bus, sizeof neutral);
    p.env_vel[0] = 100;
    engine_init_v4(&p);
    engine_note(1, 60, 64);
    ticks(4);
    memcpy(scaled, host_bus, sizeof scaled);
    float velocity = 64 / 127.f;
    int measured = 0;
    for (int i = 0; i < TICK; i++) {
        if (fabsf(neutral[i]) > 1e-5f) {
            assert(fabsf(scaled[i] / neutral[i] - velocity) < 2e-4f);
            measured++;
        }
    }
    assert(measured > 16);
    printf("  ENV output: raw progress preserved; operator and all E routes scaled once OK\n");
}

static int expected_ticks(int mode, int stage, int x, float scale)
{
    return (int)ceilf(env_time_ms(mode, stage, x) * scale *
                      ((float)FS / (1000.f * TICK)) - 1e-4f);
}
static void measure_attack_release(PatchV4 *p, int midi, int *attack, int *release, float *sustain)
{
    engine_init_v4(p);
    engine_note(1, midi, 127);
    int slot = voice_slot(1);
    assert(slot >= 0);
    int n = 0;
    do {
        tick();
        n++;
        assert(n < 3000);
    } while (syn.v[slot].op[0].stage == RISE);
    *attack = n;
    n = 0;
    while (syn.v[slot].op[0].stage != HOLD) {
        tick();
        assert(++n < 3000);
    }
    *sustain = syn.v[slot].op[0].env;
    engine_note(1, midi, 0);
    n = 0;
    while (syn.v[slot].op[0].env > 0.f) {
        tick();
        assert(++n < 3000);
    }
    *release = n;
}
static void test_key_follow_times_and_curves(void)
{
    static const int modes[] = {ENV_NORMAL, ENV_SNAPPY, ENV_ANALOG};
    for (int m = 0; m < 3; m++) {
        PatchV4 p;
        carrier(&p);
        p.g[ENV_MODE] = (int8_t)modes[m];
        p.env_key[0] = 100;
        int a4, r4, a5, r5;
        float s4, s5;
        measure_attack_release(&p, 60, &a4, &r4, &s4);
        measure_attack_release(&p, 72, &a5, &r5, &s5);
        int ea4 = expected_ticks(modes[m], ENV_STAGE_ATTACK, 40, 1.f);
        int er4 = expected_ticks(modes[m], ENV_STAGE_RELEASE, 50, 1.f);
        int ea5 = expected_ticks(modes[m], ENV_STAGE_ATTACK, 40, .5f);
        int er5 = expected_ticks(modes[m], ENV_STAGE_RELEASE, 50, .5f);
        assert(abs(a4 - ea4) <= 1 && abs(r4 - er4) <= 1);
        assert(abs(a5 - ea5) <= 2 && abs(r5 - er5) <= 2);
        assert(a5 < a4 && r5 < r4);
        assert(fabsf(s4 - .4f) < 1e-5f && fabsf(s5 - .4f) < 1e-5f);
        printf("  key mode %d: C4 A/R %d/%d, C5 +100%% A/R %d/%d ticks; Sustain %.3f\n",
               modes[m], a4, r4, a5, r5, s5);
    }
    PatchV4 p;
    carrier(&p);
    p.env_key[0] = -100;
    int a, r;
    float s;
    measure_attack_release(&p, 72, &a, &r, &s);
    assert(abs(a - expected_ticks(ENV_NORMAL, ENV_STAGE_ATTACK, 40, 2.f)) <= 2);
    assert(abs(r - expected_ticks(ENV_NORMAL, ENV_STAGE_RELEASE, 50, 2.f)) <= 2);
    for (int note = 0; note <= 127; note += 127)
        for (int sign = -1; sign <= 1; sign += 2) {
            carrier(&p);
            p.env_key[0] = (int8_t)(sign * 100);
            engine_init_v4(&p);
            engine_note(1, note, 100);
            ticks(300);
            int slot = voice_slot(1);
            assert(slot >= 0);
            float scale = syn.resp[slot].key_scale[0];
            assert(isfinite(scale) && scale >= 1.f / 256.f - 1e-6f && scale <= 256.f + 1e-4f);
        }
    printf("  Key Follow: negative sign, extreme notes and deterministic release bounds OK\n");
}

static void test_amp_before_filter(void)
{
    static float full[TICK], flat[TICK];
    PatchV4 p;
    carrier(&p);
    p.g[PLAY_MODE] = PLAY_MONO;
    p.g[FILTER_ON] = 1;
    p.g[FILTER_MODEL] = FILTER_K35;
    p.g[CUTOFF] = 50;
    p.g[RESONANCE] = 20;
    p.v[ATTACK][0] = p.v[DECAY][0] = 0;
    p.v[SUSTAIN][0] = 100;
    engine_init_v4(&p);
    engine_note(1, 60, 64);
    ticks(4);
    memcpy(full, host_dry, sizeof full);
    p.amp_vel = 0;
    engine_init_v4(&p);
    engine_note(1, 60, 64);
    ticks(4);
    memcpy(flat, host_dry, sizeof flat);
    float velocity = 64 / 127.f;
    int measured = 0;
    for (int i = 0; i < TICK; i++) {
        if (fabsf(flat[i]) > 1e-5f) {
            assert(fabsf(full[i] / flat[i] - velocity) < 2e-4f);
            measured++;
        }
    }
    assert(measured > 16);
    int slot = voice_slot(1);
    assert(slot >= 0);
    assert(fabsf(route_src_val(VEL, &syn.v[slot]) - velocity) < 1e-6f);
    assert(fabsf(syn.resp[slot].amp_target - 1.f) < 1e-6f);
    printf("  Amp Velocity: exact pre-filter 1 -> v law; VEL source independent OK\n");
}

static void test_live_legato_and_voices(void)
{
    PatchV4 p;
    carrier(&p);
    p.g[PLAY_MODE] = PLAY_MONO;
    p.g[LEGATO] = 1;
    p.env_vel[0] = 100;
    p.env_key[0] = 100;
    p.amp_vel = 50;
    engine_init_v4(&p);
    engine_note(1, 60, 100);
    ticks(20);
    int slot = voice_slot(1);
    assert(slot >= 0);
    Voice *v = &syn.v[slot];
    float env = v->op[0].env, phase = v->op[0].phase, velocity = v->velocity;
    uint32_t age = v->age;
    float env_gain = syn.resp[slot].env_target[0], amp_target = syn.resp[slot].amp_target;
    engine_note(2, 72, 30);
    assert(v->op[0].env == env && v->op[0].phase == phase && v->age == age);
    assert(v->velocity == velocity); /* existing legato and VEL source stay unchanged */
    assert(fabsf(syn.resp[slot].key_target[0] - .5f) < 1e-6f);
    assert(syn.resp[slot].env_target[0] == env_gain && syn.resp[slot].amp_target == amp_target);
    tick();
    assert(isfinite(v->op[0].env) && syn.resp[slot].key_scale[0] < 1.f);
    float tied_phase = v->op[0].phase;
    engine_note(2, 72, 0);
    assert(v->held && v->id == 1 && fabsf(syn.resp[slot].key_target[0] - 1.f) < 1e-6f);
    assert(v->op[0].phase == tied_phase);
    engine_note(1, 60, 0);
    ticks(300);
    assert(engine_count() == 0);

    carrier(&p);
    for (int i = 0; i < 4; i++) {
        p.env_vel[i] = (int8_t)(i & 1 ? -100 : 100);
        p.env_key[i] = (int8_t)(i & 1 ? 100 : -100);
    }
    p.amp_vel = 50;
    engine_init_v4(&p);
    static const int notes[] = {60, 64, 67, 72}, vels[] = {30, 60, 90, 127};
    for (int i = 0; i < 4; i++)
        engine_note(10 + i, notes[i], vels[i]);
    for (int i = 0; i < 4; i++) {
        int slot_i = voice_slot(10 + i);
        assert(slot_i >= 0);
        float velocity = vels[i] / 127.f;
        assert(fabsf(syn.resp[slot_i].env_target[i] -
                     response_gain(p.env_vel[i] * .01f, velocity)) < 1e-6f);
        assert(fabsf(syn.resp[slot_i].amp_target - response_gain(.5f, velocity)) < 1e-6f);
    }
    ticks(20);
    float raw_before[4];
    for (int i = 0; i < 4; i++)
        raw_before[i] = syn.v[i].op[0].env;
    p.env_vel[0] = -100;
    p.env_key[0] = 100;
    p.amp_vel = 0;
    engine_set_v4(&p);
    for (int i = 0; i < 4; i++)
        assert(syn.v[i].op[0].env == raw_before[i]); /* live patch never resets progress */
    ticks(150);
    engine_note(14, 76, 110); /* steal with active response */
    ticks(100);
    assert(engine_count() <= VOICES);
    carrier(&p);
    engine_set_v4(&p);
    ticks(500);
    for (int i = 0; i < VOICES; i++) {
        if (!syn.v[i].active)
            continue;
        assert(syn.resp[i].env_gain[0] == 1.f && syn.resp[i].key_scale[0] == 1.f);
        assert(syn.resp[i].amp_gain == syn.v[i].velocity);
    }
    printf("  live changes, legato, four voices, steal and neutral return OK\n");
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
static void test_cpu2_response_fallback(void)
{
    enum { N = 120 };
    static int32_t ref[N * 2 * TICK], split[N * 2 * TICK], fall[N * 2 * TICK], refused[N * 2 * TICK];
    PatchV4 p;
    carrier(&p);
    p.g[FILTER_ON] = 1;
    p.g[FILTER_MODEL] = FILTER_LADDER;
    for (int i = 0; i < 4; i++) {
        p.env_vel[i] = (int8_t)(i & 1 ? -75 : 75);
        p.env_key[i] = (int8_t)(i & 1 ? 100 : -100);
    }
    p.amp_vel = 65;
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
    printf("  CPU2 active response: split max %d LSB, exact late/refused fallback OK\n", maxdiff);
}
#endif

int main(void)
{
    printf("P2.2 response DSP tests:\n");
    test_gain_laws();
    test_envelope_output_and_routes();
    test_key_follow_times_and_curves();
    test_amp_before_filter();
    test_live_legato_and_voices();
#if FM1B_CPU2
    test_cpu2_response_fallback();
#endif
    printf("OK. Engine %zu B, Voice %zu B, Response %zu B\n", sizeof syn, sizeof(Voice), sizeof(Response));
    return 0;
}
