/* PRISME 03 lot 13.1 — Chorus A (Double), selected from the read-only 13A study.
 * Algorithm and required helpers copied from fx/fx_chorus.c and fx/fx_math.h;
 * variants B and C are intentionally not included. Normalised Rate/Depth/Width/Mix,
 * stereo in-place processing, no allocation and no libm. Mix 0 is bit-exact dry. */
#ifndef PRISME_FX_CHORUS_H
#define PRISME_FX_CHORUS_H

#include <stdint.h>
#include "fx_math.h"

#define FX_CHORUS_RING 1024 /* 23.2 ms at 44.1 kHz, shared read history */

/* A: double line, quadrature stereo LFO. State layout matches the 13A study. */
typedef struct {
    float bufL[FX_CHORUS_RING];
    float bufR[FX_CHORUS_RING];
    int w;
    float phase;
    float rate, depth, width, mix;
    float tr, td, tw, tm;
} FxChorusDouble;

_Static_assert(sizeof(FxChorusDouble) == 8232, "Chorus A state matches the 13A study");

#define CH_K 0.0015f /* ~15 ms one-pole smoothing at 44.1 kHz */
#define CH_RATE_MIN 0.1f
#define CH_RATE_MAX 6.0f
#define CH_DOUBLE_TRIM 1.00f

static float clamp01(float x)
{
    return x < 0.f ? 0.f : x > 1.f ? 1.f : x;
}

static float PLAT_RAM_CODE rate_hz(float r)
{
    return CH_RATE_MIN + (CH_RATE_MAX - CH_RATE_MIN) * r;
}

static void PLAT_RAM_CODE advance_phase(float *phase, float inc)
{
    float p = *phase + inc;
    if (p >= 1.f)
        p -= 1.f;
    *phase = p;
}

static float PLAT_RAM_CODE wrap_turn(float t)
{
    while (t >= 1.f)
        t -= 1.f;
    while (t < 0.f)
        t += 1.f;
    return t;
}

static void fx_chorus_double_set(FxChorusDouble *s, float rate, float depth, float width, float mix);

static void fx_chorus_double_init(FxChorusDouble *s, float rate, float depth, float width, float mix)
{
    *s = (FxChorusDouble){0};
    fx_chorus_double_set(s, rate, depth, width, mix);
    s->rate = s->tr;
    s->depth = s->td;
    s->width = s->tw;
    s->mix = s->tm;
}

static void fx_chorus_double_set(FxChorusDouble *s, float rate, float depth, float width, float mix)
{
    s->tr = clamp01(rate);
    s->td = clamp01(depth);
    s->tw = clamp01(width);
    s->tm = clamp01(mix);
}

static void PLAT_RAM_CODE fx_chorus_double_process(FxChorusDouble *s, float *l, float *r, int n)
{
    for (int i = 0; i < n; i++) {
        float inL = l[i], inR = r[i];
        float inc, phase, lfoL, lfoR, amp, dL, dR, rawL, rawR, mid, wetL, wetR, m;
        int w = s->w;

        s->rate = fx_smooth(s->rate, s->tr, CH_K);
        s->depth = fx_smooth(s->depth, s->td, CH_K);
        s->width = fx_smooth(s->width, s->tw, CH_K);
        s->mix = fx_smooth(s->mix, s->tm, CH_K);

        inc = rate_hz(s->rate) * (1.f / FX_FS);
        advance_phase(&s->phase, inc);
        phase = s->phase;
        lfoL = fx_sin_turn(phase);
        lfoR = fx_sin_turn(wrap_turn(phase + 0.25f * s->width));
        amp = 4.0f * (FX_FS * 0.001f) * s->depth; /* up to +/-4 ms */
        dL = 10.0f * (FX_FS * 0.001f) + amp * lfoL;
        dR = 10.0f * (FX_FS * 0.001f) + amp * lfoR;

        s->bufL[w] = inL;
        s->bufR[w] = inR;
        rawL = fx_read_ring(s->bufL, w, FX_CHORUS_RING, dL);
        rawR = fx_read_ring(s->bufR, w, FX_CHORUS_RING, dR);
        mid = 0.5f * (rawL + rawR);
        wetL = (mid + s->width * (rawL - mid)) * CH_DOUBLE_TRIM;
        wetR = (mid + s->width * (rawR - mid)) * CH_DOUBLE_TRIM;
        m = s->mix;
        if (m <= 0.f) {
            l[i] = inL;
            r[i] = inR;
        } else {
            l[i] = inL * (1.f - m) + wetL * m;
            r[i] = inR * (1.f - m) + wetR * m;
        }
        if (++w >= FX_CHORUS_RING)
            w = 0;
        s->w = w;
    }
}

#endif
