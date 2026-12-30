/* PRISME 03 lot 13.3 — reusable Chorus A + Plate C cascade tests. */
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "engine.c"

static int32_t pcm[2 * TICK];
static const int midi[4] = {48, 55, 64, 70};
static const int vel[4] = {105, 88, 92, 78};

typedef struct {
    float bus_peak, pre_peak, out_peak, max_step;
    float old_l, old_r;
    int have_old, protected_samples;
} Metrics;

static void active_patch(PatchV3 *p, int slot)
{
    factory_v3(p, slot);
    p->fx[FX_CH_RATE] = 30; p->fx[FX_CH_DEPTH] = 55;
    p->fx[FX_CH_WIDTH] = 85; p->fx[FX_CH_MIX] = 35;
    p->fx[FX_PL_SIZE] = 55; p->fx[FX_PL_DECAY] = 65;
    p->fx[FX_PL_TONE] = 65; p->fx[FX_PL_MIX] = 30;
    p->g[FILTER_ON] = 1;
    p->g[FILTER_MODEL] = FILTER_LADDER;
    p->g[CUT1_SRC] = L1; p->g[CUT1_DEPTH] = 35;
    p->g[CUT2_SRC] = X1; p->g[CUT2_DEPTH] = -30;
    p->g[CUT3_SRC] = KEY; p->g[CUT3_DEPTH] = 45;
    p->g[CUT4_SRC] = VEL; p->g[CUT4_DEPTH] = 60;
    p->msrc[MSRC_RATIO][0] = L1; p->mdepth[MSRC_RATIO][0] = 12;
    p->msrc[MSRC_FINE][1] = L2; p->mdepth[MSRC_FINE][1] = -25;
    p->msrc[MSRC_LEVEL][2] = L4; p->mdepth[MSRC_LEVEL][2] = 25;
}

static void notes(int on)
{
    for (int k = 0; k < 4; k++)
        engine_note(1000 + midi[k], midi[k], on ? vel[k] : 0);
}

static void tick(void)
{
    engine_render(pcm, TICK, 4096);
    for (int j = 0; j < 2 * TICK; j++)
        assert(abs(pcm[j]) <= 8388607);
}

static void ticks(int n)
{
    for (int i = 0; i < n; i++)
        tick();
}

static void measure(Metrics *m)
{
    for (int j = 0; j < TICK; j++) {
        float l = host_plate[j], r = host_plate_r[j];
        float pl = host_pre[j], pr = host_pre_r[j];
        assert(isfinite(l) && isfinite(r) && isfinite(pl) && isfinite(pr));
        m->bus_peak = fmaxf(m->bus_peak, fmaxf(fabsf(l), fabsf(r)));
        m->pre_peak = fmaxf(m->pre_peak, fmaxf(fabsf(pl), fabsf(pr)));
        m->out_peak = fmaxf(m->out_peak,
                            fmaxf(fabsf((float)pcm[2 * j]), fabsf((float)pcm[2 * j + 1])) / 8388608.f);
        if (fabsf(pl) > .5f || fabsf(pr) > .5f)
            m->protected_samples++;
        if (m->have_old) {
            m->max_step = fmaxf(m->max_step, fabsf(l - m->old_l));
            m->max_step = fmaxf(m->max_step, fabsf(r - m->old_r));
        }
        m->old_l = l; m->old_r = r; m->have_old = 1;
    }
}

static void measure_ticks(Metrics *m, int n)
{
    for (int i = 0; i < n; i++) {
        tick();
        measure(m);
    }
}

static int test_panic(void)
{
    int bad = 0;
    for (int kind = 0; kind < 3; kind++) {
        PatchV3 p;
        active_patch(&p, 2);
        engine_init_v3(&p);
        notes(1);
        ticks(128);
        assert(engine_count() == 4 && chorus.mix > 0.f && plate.mix > 0.f);
        if (kind == 0)
            engine_stop();
        else
            engine_midi((uint32_t)(0xb0 + kind - 1) << 8 | (uint32_t)(kind == 1 ? 120 : 123) << 16);
        assert(engine_count() == 0);
        assert(fabsf(chorus.tm - .35f) < 1e-6f && fabsf(plate.tmix - .30f) < 1e-6f);
        float bus_peak = 0.f, pcm_peak = 0.f;
        /* Old note-offs and subsequent silence must not reveal the old tail. */
        notes(0);
        for (int t = 0; t < 16; t++) {
            tick();
            for (int j = 0; j < TICK; j++) {
                bus_peak = fmaxf(bus_peak, fmaxf(fabsf(host_plate[j]), fabsf(host_plate_r[j])));
                pcm_peak = fmaxf(pcm_peak, fmaxf((float)abs(pcm[2 * j]), (float)abs(pcm[2 * j + 1])));
            }
        }
        printf("  panic kind %d: post-stop bus peak %.9g, PCM peak %.9g\n", kind, bus_peak, pcm_peak);
        if (bus_peak != 0.f || pcm_peak != 0.f)
            bad++;
        /* A new note is immediate, with the current preset's FX targets kept. */
        engine_note(2000, 72, 100);
        assert(engine_count() == 1 && chorus.tm > 0.f && plate.tmix > 0.f);
        ticks(4);
        engine_stop();
    }
    return bad;
}

static void test_levels(void)
{
    PatchV3 p;
    active_patch(&p, 2);
    engine_init_v3(&p);
    notes(1);
    ticks(256);
    Metrics m = {0};
    measure_ticks(&m, 128);
    assert(engine_count() == 4);
    assert(m.bus_peak > 0.f && m.pre_peak > 0.f && m.out_peak > 0.f);
    assert(m.bus_peak < 4.f && m.pre_peak < 4.f && m.out_peak <= 1.f);
    printf("  cascade levels: bus %.4f, pre-protection %.4f, output %.4f, protected samples %d, max step %.4f\n",
           m.bus_peak, m.pre_peak, m.out_peak, m.protected_samples, m.max_step);
    engine_stop();
}

static void settle_bypass(PatchV3 *p, Metrics *m)
{
    p->fx[FX_CH_MIX] = 0;
    p->fx[FX_PL_MIX] = 0;
    engine_set_v3(p);
    int settled = 0;
    for (int t = 0; t < 4096 && !settled; t++) {
        tick(); measure(m);
        settled = chorus.mix == 0.f && plate.mix == 0.f;
    }
    assert(settled);
    tick(); measure(m);
    assert(memcmp(host_bus, host_plate, sizeof host_bus) == 0);
    assert(memcmp(host_bus_r, host_plate_r, sizeof host_bus_r) == 0);
}

static void test_transitions_and_silence(void)
{
    PatchV3 p;
    active_patch(&p, 2);
    engine_init_v3(&p);
    notes(1);
    ticks(64);
    Metrics mix = {0}, recall = {0}, tail = {0};
    float old_chorus = chorus.mix, old_plate = plate.mix;
    p.fx[FX_CH_MIX] = p.fx[FX_PL_MIX] = 0;
    engine_set_v3(&p);
    assert(chorus.mix == old_chorus && plate.mix == old_plate);
    tick(); measure(&mix);
    assert(chorus.mix < old_chorus && plate.mix < old_plate);
    settle_bypass(&p, &mix);

    /* Recall another preset without clearing voices or effect histories. */
    int old_w = chorus.w, old_pre = plate.core.wpre;
    active_patch(&p, 0);
    p.fx[FX_CH_MIX] = 45; p.fx[FX_PL_MIX] = 40;
    int ids[4];
    for (int i = 0; i < 4; i++) ids[i] = syn.v[i].id;
    engine_set_v3(&p);
    assert(chorus.w == old_w && plate.core.wpre == old_pre);
    for (int i = 0; i < 4; i++) assert(syn.v[i].id == ids[i]);
    assert(engine_count() == 4);
    measure_ticks(&recall, 64);
    settle_bypass(&p, &recall);

    /* Return to an audible cascade, then release into a deterministic tail. */
    active_patch(&p, 2);
    p.fx[FX_PL_DECAY] = 25;
    engine_set_v3(&p);
    measure_ticks(&tail, 64);
    assert(chorus.mix > 0.f && plate.mix > 0.f);
    notes(0);
    int clear = 0, last = -1;
    for (int t = 0; t < 12 * FS / TICK && clear < 8; t++) {
        tick(); measure(&tail);
        int nonzero = 0;
        for (int j = 0; j < TICK; j++) {
            if (host_plate[j] != 0.f || host_plate_r[j] != 0.f ||
                pcm[2 * j] != 0 || pcm[2 * j + 1] != 0)
                nonzero = 1;
        }
        if (nonzero) { clear = 0; last = t; }
        else clear++;
    }
    assert(clear >= 8 && engine_count() == 0);
    assert(mix.max_step < 4.f && recall.max_step < 4.f && tail.max_step < 4.f);
    printf("  transitions: max steps mix %.4f, recall %.4f, return/tail %.4f; silence %.3f s\n",
           mix.max_step, recall.max_step, tail.max_step, (last + 1) * TICK / (double)FS);
    engine_stop();
}

int main(void)
{
    int panic_bad = test_panic();
    if (panic_bad) {
        printf("FAIL: %d panic cases retained audible FX history\n", panic_bad);
        return 1;
    }
    test_levels();
    test_transitions_and_silence();
    puts("cascade tests passed");
    return 0;
}
