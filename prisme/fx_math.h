/* PRISME 03 lots 13.1/13.2 — shared float32 helpers from the read-only 13A
 * fx_math.h. No heap and no libm. */
#ifndef PRISME_FX_MATH_H
#define PRISME_FX_MATH_H

#include <stdint.h>

#ifndef PLAT_RAM_CODE
#define PLAT_RAM_CODE /* standalone host/reference builds */
#endif

#define FX_TWO_PI 6.28318530717959f
#define FX_FS 44100.f
#define FX_FLUSH 1e-20f

typedef union { float f; uint32_t u; } fx_bits_t;

static inline __attribute__((always_inline)) float fx_absf(float x)
{
    fx_bits_t b;
    b.f = x;
    b.u &= 0x7fffffffu;
    return b.f;
}

static inline __attribute__((always_inline)) float fx_clampf(float x, float lo, float hi)
{
    return x < lo ? lo : x > hi ? hi : x;
}

static inline __attribute__((always_inline)) float fx_floorf(float x)
{
    int32_t i = (int32_t)x;
    float f = (float)i;
    return f > x ? f - 1.f : f;
}

static inline __attribute__((always_inline)) float fx_exp2f(float x)
{
    fx_bits_t b;
    int n;
    float f, p;
    if (x < -60.f)
        return 0.f;
    if (x > 60.f)
        x = 60.f;
    n = (int)x;
    if ((float)n > x)
        n--;
    f = x - (float)n;
    p = 1.f + f * (0.69314718f + f * (0.24022651f + f * (0.05550411f +
        f * (0.009618129f + f * (0.001333356f + f * 0.000154035f)))));
    b.f = p;
    b.u += (uint32_t)n << 23;
    return b.f;
}

static inline __attribute__((always_inline)) float fx_sqrtf(float x)
{
    fx_bits_t b;
    float y;
    if (x <= 0.f)
        return 0.f;
    b.f = x;
    b.u = (b.u >> 1) + 0x1fc00000u;
    y = b.f;
    y = 0.5f * (y + x / y);
    y = 0.5f * (y + x / y);
    y = 0.5f * (y + x / y);
    return y;
}

static inline __attribute__((always_inline)) float fx_sin_turn(float t)
{
    float x, f, a, a2, s;
    int q;
    t -= fx_floorf(t);
    if (t < 0.f)
        t += 1.f;
    x = t * 4.f;
    q = (int)x;
    if (q > 3)
        q = 3;
    f = x - (float)q;
    if (q & 1)
        f = 1.f - f;
    a = f * 1.57079632679f;
    a2 = a * a;
    s = a * (1.f + a2 * (-1.f / 6.f + a2 * (1.f / 120.f + a2 * (-1.f / 5040.f))));
    return q >= 2 ? -s : s;
}

/* Same polynomial as fx_sin_turn for a phase already wrapped to [0, 1):
 * skips the unreachable floor/negative reduction. Bit-identical in range. */
static inline __attribute__((always_inline)) float fx_sin_turn_unit(float t)
{
    float x, f, a, a2, s;
    int q;
    x = t * 4.f;
    q = (int)x;
    if (q > 3)
        q = 3;
    f = x - (float)q;
    if (q & 1)
        f = 1.f - f;
    a = f * 1.57079632679f;
    a2 = a * a;
    s = a * (1.f + a2 * (-1.f / 6.f + a2 * (1.f / 120.f + a2 * (-1.f / 5040.f))));
    return q >= 2 ? -s : s;
}

static inline __attribute__((always_inline)) float fx_smooth(float cur, float target, float k)
{
    cur += (target - cur) * k;
    if (fx_absf(cur - target) < 1e-5f)
        cur = target;
    return cur;
}

static inline __attribute__((always_inline)) float fx_flush(float x)
{
    return fx_absf(x) < FX_FLUSH ? 0.f : x;
}

static inline __attribute__((always_inline)) float fx_read_ring(const float *buf, int w, int n, float delay)
{
    float pos, frac;
    int i0, i1;
    if (delay < 1.f)
        delay = 1.f;
    else if (delay > (float)(n - 2))
        delay = (float)(n - 2);
    pos = (float)w - delay;
    if (pos < 0.f)
        pos += (float)n;
    if (pos >= (float)n)
        pos -= (float)n;
    if (pos < 0.f)
        pos = 0.f;
    i0 = (int)pos;
    frac = pos - (float)i0;
    i1 = i0 + 1;
    if (i1 >= n)
        i1 = 0;
    return buf[i0] + (buf[i1] - buf[i0]) * frac;
}

/* Caller guarantees 1 < delay < n - 2 (Chorus and Plate C state ranges):
 * skips the clamp/wrap tests that can never fire, same interpolation. */
static inline __attribute__((always_inline)) float fx_read_ring_fast(const float *buf, int w, int n, float delay)
{
    float pos = (float)w - delay;
    int i0, i1;
    float frac;
    if (pos < 0.f)
        pos += (float)n;
    i0 = (int)pos;
    frac = pos - (float)i0;
    i1 = i0 + 1;
    if (i1 >= n)
        i1 = 0;
    return buf[i0] + (buf[i1] - buf[i0]) * frac;
}

static inline __attribute__((always_inline)) float fx_allpass_fixed(float *buf, int *w, int n, float g, float x)
{
    int i = *w;
    float d = buf[i];
    float v = x + g * d;
    v = fx_flush(v);
    buf[i] = v;
    if (++i >= n)
        i = 0;
    *w = i;
    return d - g * v;
}

#endif
