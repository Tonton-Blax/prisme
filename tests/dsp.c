/* Inspect endpoints as well as PCM, including a mid-ramp reversal. */
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include "engine.c"

static int32_t pcm[2 * APP_BLOCK];
static void block(void)
{
    engine_render(pcm, APP_BLOCK, 4096);
    for (unsigned j = 0; j < 2 * APP_BLOCK; j += 2) {
        assert(pcm[j] == pcm[j + 1] && abs(pcm[j]) <= 8388607);
    }
}
static uint32_t packet(int status, int d1, int d2)
{
    return ((uint32_t)(status & 255) << 8) | ((uint32_t)(d1 & 127) << 16) |
           ((uint32_t)(d2 & 127) << 24);
}
static uint64_t hash_sample(uint64_t h, int32_t x)
{
    h ^= (uint32_t)x;
    h *= 1099511628211ull;
    return h;
}
static void run_tick(int n)
{
    for (int i = 0; i < n; i++) {
        engine_render(pcm, TICK, 4096);
        for (int j = 0; j < 2 * TICK; j += 2) {
            assert(pcm[j] == pcm[j + 1] && abs(pcm[j]) <= 8388607);
            assert(isfinite((float)pcm[j]));
        }
    }
}
static void pm_test_patch(Patch *p)
{
    patch_defaults(p);
    p->v[INDEX][0] = 60;
    p->v[PM_SRC][0] = O2;
    p->v[MIX][0] = 100;
    p->v[RATIO][0] = 3;
    p->v[RATIO][1] = 3;
    for (int k = 0; k < 4; k++) {
        p->v[ATTACK][k] = 0;
        p->v[DECAY][k] = 0;
        p->v[SUSTAIN][k] = 100;
        p->v[RELEASE][k] = 0;
    }
}
static uint64_t scenario_hash(const Patch *p, int midi, int velocity, int cc_controller, int cc_value)
{
    static const uint8_t map[4] = BANK_CC_DEFAULT;
    engine_init(p);
    engine_cc_map(map);
    if (cc_controller >= 0)
        engine_midi(packet(0xB0, cc_controller, cc_value));
    run_tick(140);
    engine_midi(packet(0x90, midi, velocity));
    run_tick(8);
    uint64_t h = 1469598103934665603ull;
    for (int t = 0; t < 24; t++) {
        engine_render(pcm, TICK, 4096);
        for (int j = 0; j < 2 * TICK; j += 2) {
            assert(pcm[j] == pcm[j + 1] && abs(pcm[j]) <= 8388607);
            h = hash_sample(h, pcm[j]);
        }
    }
    return h;
}
static void close_to(float got, float want)
{
    assert(fabsf(got - want) < 1e-5f);
}
static void test_sources_and_pm_mod(void)
{
    assert(fabsf(key_norm(0.f)) < 1e-6f);
    assert(fabsf(key_norm(12.f) - .25f) < 1e-6f);
    assert(fabsf(key_norm(-12.f) + .25f) < 1e-6f);
    assert(fabsf(key_norm(48.f) - 1.f) < 1e-6f);
    assert(fabsf(key_norm(-48.f) + 1.f) < 1e-6f);
    assert(fabsf(key_norm(120.f) - 1.f) < 1e-6f);
    assert(fabsf(key_norm(-120.f) + 1.f) < 1e-6f);
    /* Unipolar law: 0 / 0.5 / 1 for depth +100 %, 0 %, -100 %. */
    static const int unis[] = {E1, VEL, X1, X4};
    for (unsigned u = 0; u < sizeof unis / sizeof *unis; u++) {
        int src = unis[u];
        for (int s = 0; s <= 2; s++) {
            float x = .5f * s;
            close_to(pm_mod_factor(src, 1.f, x), x);
            close_to(pm_mod_factor(src, -1.f, x), 1.f - x);
            close_to(pm_mod_factor(src, 0.f, x), 1.f);
        }
        close_to(pm_mod_factor(src, .5f, .5f), .75f);
        close_to(pm_mod_factor(src, -.5f, .5f), .75f);
        close_to(pm_mod_factor(src, -.25f, .5f), .875f);
        for (int k = -100; k <= 100; k++) {
            float d = k * .01f, v = pm_mod_factor(src, d, .37f);
            assert(v >= 0.f && v <= 1.f);
        }
    }
    /* Bipolar sources keep the bounded signed law. */
    static const int bis[] = {L1, L4, KEY};
    for (unsigned b = 0; b < sizeof bis / sizeof *bis; b++) {
        int src = bis[b];
        close_to(pm_mod_factor(src, 0.f, .73f), 1.f);
        close_to(pm_mod_factor(src, 1.f, .5f), .5f);
        close_to(pm_mod_factor(src, -1.f, .5f), -.5f);
        close_to(pm_mod_factor(src, 1.f, -1.f), -1.f);
        close_to(pm_mod_factor(src, -1.f, 1.f), -1.f);
        close_to(pm_mod_factor(src, 1.f, 1.f), 1.f);
        close_to(pm_mod_factor(src, 1.f, 0.f), 0.f);
        for (int k = -100; k <= 100; k++) {
            float d = k * .01f, v = pm_mod_factor(src, d, -.41f);
            assert(v >= -1.f && v <= 1.f);
        }
    }
    close_to(pm_mod_factor(NONE, 1.f, .5f), 1.f);
    close_to(pm_mod_factor(NONE, -1.f, .5f), 1.f);
    /* OFF with a non-zero depth is neutral at init and while playing. */
    Patch offp;
    pm_test_patch(&offp);
    offp.v[PM_MOD_SRC][0] = NONE;
    offp.v[PM_MOD][0] = 100;
    engine_init(&offp);
    assert(syn.pmmod[0] == 0.f && syn.pmmodsrc[0] == NONE);
    Patch base = offp;
    base.v[PM_MOD][0] = 0;
    assert(scenario_hash(&offp, 69, 100, -1, 0) == scenario_hash(&base, 69, 100, -1, 0));
    /* X1 unipolar: source 0, ~0.5, 1 at both depth polarities. */
    Patch x, zero;
    pm_test_patch(&x);
    x.v[PM_MOD_SRC][0] = X1;
    zero = x;
    zero.v[INDEX][0] = 0;
    zero.v[PM_MOD_SRC][0] = NONE;
    zero.v[PM_MOD][0] = 0;
    uint64_t hz = scenario_hash(&zero, 69, 100, -1, 0);
    static const int cvals[] = {0, 64, 127};
    for (int k = 0; k < 3; k++) {
        int c = cvals[k];
        Patch p0 = x, pp = x, pm = x;
        p0.v[PM_MOD][0] = 0;
        pp.v[PM_MOD][0] = 100;
        pm.v[PM_MOD][0] = -100;
        uint64_t h0 = scenario_hash(&p0, 69, 100, 1, c);
        uint64_t hp = scenario_hash(&pp, 69, 100, 1, c);
        uint64_t hm = scenario_hash(&pm, 69, 100, 1, c);
        if (c == 0) {
            assert(hp == hz);
            assert(hm == h0);
        } else if (c == 127) {
            assert(hp == h0);
            assert(hm == hz);
        } else {
            assert(hp != h0 && hm != h0 && hp != hm);
        }
    }
    /* VEL: -100 % means less PM at high velocity, never a phase inversion. */
    Patch v, vbase, vplus, vminus, vflip;
    pm_test_patch(&v);
    v.v[PM_MOD_SRC][0] = VEL;
    vbase = v;
    vbase.v[PM_MOD][0] = 0;
    vplus = v;
    vplus.v[PM_MOD][0] = 100;
    vminus = v;
    vminus.v[PM_MOD][0] = -100;
    vflip = vplus;
    vflip.v[INDEX][0] = -60;
    uint64_t vb = scenario_hash(&vbase, 69, 100, -1, 0);
    uint64_t vp = scenario_hash(&vplus, 69, 100, -1, 0);
    uint64_t vm = scenario_hash(&vminus, 69, 100, -1, 0);
    uint64_t vf = scenario_hash(&vflip, 69, 100, -1, 0);
    assert(vp != vb && vm != vb && vp != vm && vm != vf);
    assert(scenario_hash(&vplus, 69, 127, -1, 0) ==
           scenario_hash(&vbase, 69, 127, -1, 0));
    Patch vzero = v;
    vzero.v[INDEX][0] = 0;
    vzero.v[PM_MOD_SRC][0] = NONE;
    vzero.v[PM_MOD][0] = 0;
    assert(scenario_hash(&vminus, 69, 127, -1, 0) ==
           scenario_hash(&vzero, 69, 127, -1, 0));
    /* KEY and LFO are bipolar and signed; flipped INDEX matches -100 %. */
    Patch k, kbase, kplus, kminus, kflip;
    pm_test_patch(&k);
    k.v[PM_MOD_SRC][0] = KEY;
    kbase = k;
    kbase.v[PM_MOD][0] = 0;
    kplus = k;
    kplus.v[PM_MOD][0] = 100;
    kminus = k;
    kminus.v[PM_MOD][0] = -100;
    kflip = kplus;
    kflip.v[INDEX][0] = -60;
    uint64_t kb = scenario_hash(&kbase, 84, 100, -1, 0);
    uint64_t kp = scenario_hash(&kplus, 84, 100, -1, 0);
    uint64_t km = scenario_hash(&kminus, 84, 100, -1, 0);
    assert(kp != kb && km != kb && kp != km);
    assert(scenario_hash(&kflip, 84, 100, -1, 0) == km);
    Patch l, lplus, lminus, lflip;
    pm_test_patch(&l);
    l.v[PM_MOD_SRC][0] = L1;
    l.v[SHAPE][0] = 2;
    lplus = l;
    lplus.v[PM_MOD][0] = 100;
    lminus = lplus;
    lminus.v[PM_MOD][0] = -100;
    lflip = lplus;
    lflip.v[INDEX][0] = -60;
    uint64_t lp = scenario_hash(&lplus, 69, 100, -1, 0);
    uint64_t lm = scenario_hash(&lminus, 69, 100, -1, 0);
    assert(lp != lm && scenario_hash(&lflip, 69, 100, -1, 0) == lm);
    /* KEY centred on MIDI 60 with +100 % PM Mod removes PM exactly. */
    Patch kp0, zero_pm;
    pm_test_patch(&kp0);
    kp0.v[PM_MOD_SRC][0] = KEY;
    kp0.v[PM_MOD][0] = 100;
    pm_test_patch(&zero_pm);
    zero_pm.v[INDEX][0] = 0;
    assert(scenario_hash(&kp0, 60, 100, -1, 0) ==
           scenario_hash(&zero_pm, 60, 100, -1, 0));
    /* Extended PM Source: each new source works at both INDEX polarities. */
    static const int srcs[] = {VEL, KEY, X1, X2, X3, X4};
    static const int ccdef[4] = BANK_CC_DEFAULT;
    for (int s = 0; s < 6; s++) {
        int src = srcs[s];
        Patch p;
        pm_test_patch(&p);
        p.v[PM_SRC][0] = (int8_t)src;
        int cc = src >= X1 ? ccdef[src - X1] : -1;
        int ccval = cc >= 0 ? 64 : 0;
        int note = src == KEY ? 84 : 69;
        uint64_t hp = scenario_hash(&p, note, 100, cc, ccval);
        Patch off = p;
        off.v[PM_SRC][0] = NONE;
        assert(hp != scenario_hash(&off, note, 100, cc, ccval));
        p.v[INDEX][0] = -60;
        assert(scenario_hash(&p, note, 100, cc, ccval) != hp);
    }
    /* Same source works at both PM Mod polarities through the CC path. */
    for (int s = 0; s < 4; s++) {
        int xsrc = X1 + s;
        Patch p;
        pm_test_patch(&p);
        p.v[PM_MOD_SRC][0] = (int8_t)xsrc;
        int cc = ccdef[s];
        uint64_t h0 = scenario_hash(&p, 69, 100, cc, 64);
        Patch plus = p, minus = p;
        plus.v[PM_MOD][0] = 100;
        minus.v[PM_MOD][0] = -100;
        uint64_t hp = scenario_hash(&plus, 69, 100, cc, 64);
        uint64_t hm = scenario_hash(&minus, 69, 100, cc, 64);
        assert(hp != h0 && hm != h0 && hp != hm);
    }
}
static void test_pm_mod_routing_and_preview(void)
{
    static const uint8_t map[4] = BANK_CC_DEFAULT;
    Patch p;
    pm_test_patch(&p);
    p.v[PM_MOD_SRC][0] = VEL;
    p.v[PM_MOD][0] = 100;
    engine_init(&p);
    assert(syn.pmmod[0] == 1.f && syn.pmmodsrc[0] == VEL);
    Patch off = p;
    off.v[PM_MOD_SRC][0] = NONE;
    engine_set(&off);
    engine_cc_map(map);
    engine_midi(packet(0x90, 69, 100));
    run_tick(1);
    assert(syn.pmmodsrc[0] == VEL);
    assert(fabsf(syn.pmmod[0] - .45f) < 1e-4f);
    int guard = 0;
    while (syn.pmmodsrc[0] != NONE && guard++ < 40) {
        float prev = syn.pmmod[0];
        run_tick(1);
        assert(fabsf(syn.pmmod[0]) <= fabsf(prev) + 1e-6f);
    }
    assert(syn.pmmodsrc[0] == NONE);
    run_tick(120);
    assert(syn.pmmod[0] == 0.f);
    /* Rerouting VEL -> X1 while playing passes through zero depth. */
    engine_init(&p);
    Patch rer = p;
    rer.v[PM_MOD_SRC][0] = X1;
    rer.v[PM_MOD][0] = -100;
    engine_set(&rer);
    engine_cc_map(map);
    engine_cc(1, 127);
    engine_midi(packet(0x90, 69, 100));
    run_tick(1);
    assert(syn.pmmodsrc[0] == VEL);
    assert(fabsf(syn.pmmod[0] - .45f) < 1e-4f);
    while (syn.pmmodsrc[0] != X1)
        run_tick(1);
    assert(syn.pmmod[0] < 0.f && syn.pmmod[0] > -1.f);
    run_tick(140);
    assert(fabsf(syn.pmmod[0] + 1.f) < 1e-4f);
    /* Preview applies the factor once after the quadratic index law. */
    Patch q;
    patch_defaults(&q);
    q.v[WAVE_A][0] = SAW;
    q.v[PM_SRC][0] = VEL;
    q.v[INDEX][0] = 80;
    q.v[PM_MOD_SRC][0] = L1;
    q.v[PM_MOD][0] = 100;
    q.v[SHAPE][0] = 2;
    float m = .01f * 80;
    float factor = pm_mod_factor(L1, 1.f, .5f);
    float want = wave(frac_part(.75f) + 1.5f * m * fm_fabsf(m) * 1.f * factor);
    float got = preview(&q, 0, .75f, 0);
    assert(fabsf(got - want) < 1e-5f);
    float squared = wave(frac_part(.75f) + 1.5f * m * m * factor * factor);
    assert(fabsf(got - squared) > 1e-3f);
    Patch qv = q;
    qv.v[PM_MOD_SRC][0] = VEL;
    qv.v[PM_MOD][0] = -100;
    assert(fabsf(preview(&qv, 0, .75f, 0) - wave(frac_part(.75f))) < 1e-5f);
    Patch qo = q;
    qo.v[PM_MOD_SRC][0] = NONE;
    qo.v[PM_MOD][0] = 100;
    Patch qb = qo;
    qb.v[PM_MOD][0] = 0;
    for (int k = 0; k < 4; k++)
        assert(preview(&qo, 0, .13f * k, 0) == preview(&qb, 0, .13f * k, 0));
}
static void test_o2_o1_under_vel(void)
{
    Patch p, base, off;
    pm_test_patch(&p);
    p.v[PM_MOD_SRC][0] = VEL;
    p.v[PM_MOD][0] = 100;
    base = p;
    base.v[PM_MOD_SRC][0] = NONE;
    base.v[PM_MOD][0] = 0;
    off = p;
    off.v[PM_SRC][0] = NONE;
    uint64_t h127 = scenario_hash(&p, 69, 127, -1, 0);
    assert(h127 == scenario_hash(&base, 69, 127, -1, 0));
    uint64_t h40 = scenario_hash(&p, 69, 40, -1, 0);
    assert(h40 != scenario_hash(&base, 69, 40, -1, 0));
    assert(h127 != scenario_hash(&off, 69, 127, -1, 0));
    assert(h40 != scenario_hash(&off, 69, 40, -1, 0));
}
static void test_cc_mapping(void)
{
    static const uint8_t def[4] = BANK_CC_DEFAULT;
    Patch p;
    patch_defaults(&p);
    engine_init(&p);
    engine_cc_map(def);
    engine_cc_map(0);
    engine_cc(-1, 64);
    engine_cc(120, 127);
    engine_cc(1, 999);
    assert(syn.ccraw[1] == 127);
    run_tick(1);
    assert(syn.x[0] > 0.f && syn.x[0] < .5f);
    uint8_t bad[4] = {255, 255, 255, 255};
    engine_init(&p);
    engine_cc_map(bad);
    for (int k = 0; k < 4; k++)
        assert(syn.ccmap[k] == 0);
    engine_init(&p);
    engine_cc_map(def);
    engine_midi(packet(0xB0, 1, 127));
    run_tick(1);
    assert(syn.x[0] > 0.f && syn.x[0] < .5f);
    run_tick(140);
    assert(fabsf(syn.x[0] - 1.f) < 1e-6f);
    uint8_t map2[4] = {74, 2, 11, 64};
    engine_cc_map(map2);
    run_tick(1);
    assert(syn.x[0] > .5f && syn.x[0] < 1.f);
    run_tick(140);
    assert(syn.x[0] < 1e-6f);
    engine_midi(packet(0xB0, 1, 127));
    run_tick(140);
    assert(syn.x[0] < 1e-6f);
    engine_midi(packet(0xB0, 74, 64));
    run_tick(140);
    assert(fabsf(syn.x[0] - 64.f / 127.f) < 1e-5f);
    engine_midi(packet(0xB5, 2, 127));
    run_tick(140);
    assert(fabsf(syn.x[1] - 1.f) < 1e-6f);
    engine_cc_map(bad);
    run_tick(2);
    for (int k = 0; k < 4; k++)
        assert(syn.x[k] >= 0.f && syn.x[k] <= 1.f);
    engine_init(&p);
    engine_midi(packet(0x90, 60, 100));
    assert(engine_count() == 1);
    engine_midi(packet(0xB0, 120, 0));
    assert(engine_count() == 0);
    engine_midi(packet(0x95, 60, 100));
    assert(engine_count() == 1);
    engine_midi(packet(0xB3, 123, 0));
    assert(engine_count() == 0);
}
static void test_bend_midi(void)
{
    Patch p;
    patch_defaults(&p);
    p.v[MIX][0] = 100;
    for (int i = 0; i < 4; i++) {
        p.v[RATIO][i] = 3;
        p.v[ATTACK][i] = 0;
        p.v[DECAY][i] = 0;
        p.v[SUSTAIN][i] = 100;
        p.v[RELEASE][i] = 0;
    }
    float base = 440.f / FS;
    p.g[BEND_RANGE] = 12;
    for (int target = 0; target < 4; target++) {
        p.g[BEND_TARGETS] = (int8_t)(1 << target);
        engine_init(&p);
        engine_midi(packet(0x90, 69, 100));
        run_tick(40);
        for (int i = 0; i < 4; i++)
            assert(fabsf(syn.v[0].op[i].inc - base) < 1e-5f);
        engine_midi(packet(0xE0 | target, 0, 64));
        run_tick(120);
        for (int i = 0; i < 4; i++)
            assert(fabsf(syn.v[0].op[i].inc - base) < 1e-5f);
        engine_midi(packet(0xE0 | ((target + 3) & 15), 127, 127));
        run_tick(120);
        for (int i = 0; i < 4; i++) {
            float want = base * (i == target ? 2.f : 1.f);
            assert(fabsf(syn.v[0].op[i].inc - want) < want * .001f);
        }
        engine_midi(packet(0xE0 | ((target + 7) & 15), 0, 0));
        run_tick(120);
        for (int i = 0; i < 4; i++) {
            float want = base * (i == target ? .5f : 1.f);
            assert(fabsf(syn.v[0].op[i].inc - want) < want * .001f);
        }
    }
    p.g[BEND_TARGETS] = 1;
    engine_init(&p);
    engine_midi(packet(0x90, 69, 100));
    run_tick(40);
    engine_midi(packet(0xE0, 127, 127));
    run_tick(1);
    assert(syn.bend > 0.f && syn.bend < .3f);
    assert(syn.v[0].op[0].inc > base && syn.v[0].op[0].inc < base * 2.f);
    assert(fabsf(syn.v[0].op[1].inc - base) < 1e-5f);
    p.g[BEND_RANGE] = 0;
    p.g[BEND_TARGETS] = 15;
    engine_init(&p);
    engine_midi(packet(0x90, 69, 100));
    engine_midi(packet(0xE0, 127, 127));
    run_tick(120);
    for (int i = 0; i < 4; i++)
        assert(fabsf(syn.v[0].op[i].inc - base) < 1e-5f);
    Patch e;
    pm_test_patch(&e);
    e.v[PM_MOD_SRC][0] = KEY;
    e.v[PM_MOD][0] = 100;
    e.v[PM_SRC][0] = O1;
    e.g[BEND_RANGE] = 48;
    e.g[BEND_TARGETS] = 15;
    engine_init(&e);
    engine_midi(packet(0xE0, 127, 127));
    engine_midi(packet(0x90, 127, 127));
    run_tick(160);
    engine_midi(packet(0xE0, 0, 0));
    run_tick(160);
    assert(isfinite(syn.dc));
}
static void test_preview(void)
{
    static const int srcs[] = {NONE, O1, O2, O3, O4, E1, E2, E3, E4, L1,
                               L2,   L3, L4, VEL, KEY, X1, X2, X3, X4};
    static const int msrcs[] = {NONE, E1, E4, L1, L4, VEL, KEY, X1, X4};
    static const float ts[] = {-1.7f, 0.f, .13f, .5f, 1.25f, 2.9f};
    Patch p;
    patch_defaults(&p);
    for (unsigned a = 0; a < sizeof srcs / sizeof *srcs; a++)
        for (unsigned b = 0; b < sizeof msrcs / sizeof *msrcs; b++) {
            p.v[PM_SRC][0] = (int8_t)srcs[a];
            p.v[PD_SRC][0] = (int8_t)(srcs[a] % (L4 + 1));
            p.v[PM_MOD_SRC][0] = (int8_t)msrcs[b];
            p.v[PM_MOD][0] = (int8_t)((b & 1) ? -100 : 100);
            p.v[RATIO][0] = (int8_t)(a % 19);
            p.v[RATIO][1] = (int8_t)(b % 19);
            p.v[WAVE_A][0] = (int8_t)(a % 5);
            p.v[WAVE_B][0] = (int8_t)(a % 6);
            p.v[SHAPE][0] = (int8_t)(a % 4);
            p.v[INDEX][0] = (int8_t)((b & 2) ? 100 : -100);
            p.v[AMOUNT][0] = 100;
            p.v[DEPTH][0] = -100;
            for (unsigned t = 0; t < sizeof ts / sizeof *ts; t++) {
                float v = preview(&p, 0, ts[t], 0);
                assert(isfinite(v) && fabsf(v) <= 1.01f);
                v = preview(&p, 0, ts[t], 1);
                assert(isfinite(v) && fabsf(v) <= 1.01f);
            }
        }
}
int main(void)
{
    Patch p;
    factory(&p, 3);
    engine_init(&p);
    for (int w = 0; w < 5; w++) {
        assert(fabsf(bend[w][0]) < 1e-6f && fabsf(bend[w][256]) < 1e-6f);
        for (int j = 0; j < 512; j++) {
            float t = j / 512.f;
            assert(warp(w, t, 0) == t);
            assert(fabsf(wave(t) - cosf(t * FM_TWO_PI)) < 0.00001f);
        }
    }
    engine_note(1, 69, 127);
    for (int i = 0; i < 60; i++)
        block();
    int prev = 0, crossings = 0;
    for (int i = 0; i < 345; i++) {
        block();
        for (int j = 0; j < 256; j += 2) {
            crossings += prev < 0 && pcm[j] >= 0;
            prev = pcm[j];
        }
    }
    assert(crossings >= 440 && crossings <= 441);
    /* Find an actual waveform crest and cut 76% -> zero there. */
    for (int i = 0; abs(prev) < 1600000 && i < 100; i++) {
        block();
        prev = pcm[254];
    }
    assert(abs(prev) >= 1600000);
    p.v[MIX][0] = 0;
    engine_set(&p);
    block();
    int jump = abs(pcm[0] - prev);
    printf("cut at %d, first PCM step %d (%.3f%% of previous level)\n", prev, jump, 100. * jump / abs(prev));
    assert(jump < abs(prev) / 20);
    float state = syn.gain[0].mix;
    assert(state > 0 && state < .76f);
    p.v[MIX][0] = 100;
    engine_set(&p);
    engine_render(pcm, TICK, 4096);
    assert(fabsf(syn.gain[0].mix - (state + (1 - state) * .16f)) < .000001f);
    p.v[AMOUNT][0] = 100;
    p.v[INDEX][0] = 100;
    engine_set(&p);
    int ticks = 0;
    while (syn.gain[0].base < .95f && ticks < 64) {
        engine_render(pcm, TICK, 4096);
        ticks++;
    }
    assert(ticks == 21 && syn.gain[0].pm >= 1.425f);
    printf("PD and PM reach 95%% after %d samples (%.2f ms)\n", ticks * TICK, ticks * TICK * 1000. / FS);
    p.v[PM_SRC][0] = O1;
    engine_set(&p);
    for (int i = 0; i < 32; i++) {
        float old = syn.gain[0].pm;
        engine_render(pcm, TICK, 4096);
        if (syn.pmsrc[0] == O1) {
            assert(old <= .00001f);
            break;
        }
    }
    assert(syn.pmsrc[0] == O1);
    /* All 8 routes active, self and cross feedback, signed extremes,
       changing shapes, note stealing and high notes. */
    for (int j = 0; j < 1024; j++) {
        for (int i = 0; i < 4; i++) {
            p.v[INDEX][i] = (j & 1) ? -100 : 100;
            p.v[DEPTH][i] = (j & 2) ? -100 : 100;
            p.v[MIX][i] = 100;
            p.v[PM_SRC][i] = 1 + (i + j / 24) % 4;
            p.v[PD_SRC][i] = 1 + (i + j / 12) % 12;
            p.v[RATIO][i] = (i + j) % 19;
            p.v[WAVE_A][i] = j % 5;
            p.v[WAVE_B][i] = (j + 2) % 6;
            p.v[RELEASE][i] = 0;
        }
        engine_set(&p);
        engine_note(j % 13, (j * 17) % 128, 127);
        block();
        assert(engine_count() <= 4 && isfinite(syn.dc));
    }
    for (int k = 0; k < 13; k++)
        engine_note(k, 0, 0);
    for (int i = 0; i < 100; i++)
        block();
    assert(!engine_count() && abs(pcm[254]) < 2);
    test_sources_and_pm_mod();
    test_pm_mod_routing_and_preview();
    test_o2_o1_under_vel();
    test_cc_mapping();
    test_bend_midi();
    test_preview();
    printf("OK. Engine %zu B, tables %zu B, voice %zu B, patch %zu B\n", sizeof syn,
           sizeof cosine + sizeof bend, sizeof(Voice), sizeof(Patch));
}
