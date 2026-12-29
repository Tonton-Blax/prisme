/* PRISME private DSP: Korg35 and Moog ladder low-pass filters.
 * Equations reproduced in float32 from cmajor/filters.cmajor (onepole,
 * kthreefive lowpass, moog_ladder lowpass4), with Drive = 0 the exact
 * linear reference (the Cmajor selector disables nonLinearity).
 * Included by engine.c only; not part of the public interface. */
#pragma once
#include "engine.h"
#include "fastmath.h"

#define FILTER_INLINE static inline __attribute__((always_inline))

#define FILTER_FC_MIN 50.f
#define FILTER_FC_MAX 18000.f
/* log2(18000 / 50) */
#define FILTER_SPAN_OCT 8.491853096f
#define FILTER_INV_SPAN (1.f / FILTER_SPAN_OCT)

/* Coefficient table: G = g / (1 + g) on a uniform grid in log frequency. */
#define FILTER_TABLE_N 512
#define FILTER_TABLE_LOG2 9

/* Stable resonance ceilings: Cmajor's mapping holds up to 80 %, then the
 * last fifth is compressed toward a model-specific ceiling. */
#define FILTER_K35_KMIN 0.01f
#define FILTER_K35_KMAX 1.98f
#define FILTER_LADDER_KMAX 3.8f

/* Listening gains: Ladder keeps Cmajor's x1.25 output reference. */
#define FILTER_K35_OUT 1.0f
#define FILTER_LADDER_OUT 1.25f

/* Progressive saturation, applied inside the feedback path. Small-signal
 * slope is one (comp = 1/g), so Drive cannot raise loop gain; the knee and
 * ceiling are per model. */
#define FILTER_K35_SAT_G 3.0f
#define FILTER_K35_SAT_COMP (1.f / FILTER_K35_SAT_G)
#define FILTER_LADDER_SAT_G 4.0f
#define FILTER_LADDER_SAT_COMP (1.f / FILTER_LADDER_SAT_G)
/* soft clip: x - x^3/12 up to |x| = 2, then +/- 4/3 (C1 continuous). */
#define FILTER_SOFT_KNEE 2.0f
#define FILTER_SOFT_MAX (4.f / 3.f)

/* Four control ticks (128 samples, 2.9 ms at 44.1 kHz) through dry. */
#define FILTER_FADE_TICKS 4
#define FILTER_FADE_STEP (1.f / FILTER_FADE_TICKS)

/* Filter tail release: state threshold and a bounded lifetime (1 s). */
#define FILTER_TAIL_THRESHOLD 1e-5f
#define FILTER_TAIL_MAX_TICKS (FS / TICK)

enum { FILTER_OFF_MODE = 0, FILTER_K35_MODE = 1, FILTER_LADDER_MODE = 2 };
enum { FILTER_STEADY = 0, FILTER_OUT = 2, FILTER_IN = 3 };

typedef struct {
    float z[4];      /* onepole integrator states, shared by both models */
    float c[7];      /* active model coefficients (start of tick) */
    float dc[7];     /* per-sample coefficient increments */
    float drive;     /* saturation amount 0..1 */
    float ddrive;
    float fade;      /* 0 = dry, 1 = filtered */
    float dfade;
    uint8_t mode;    /* FILTER_OFF_MODE, K35 or Ladder */
    uint8_t phase;
    uint8_t fresh;
    uint8_t drain;   /* bounded release: fade to dry before freeing */
    uint8_t moving;  /* coefficients or drive still interpolating */
} Filter;

static float filter_g_table[FILTER_TABLE_N + 1];
static int filter_tables_ready;

static void filter_tables_init(void)
{
    if (filter_tables_ready)
        return;
    for (int j = 0; j <= FILTER_TABLE_N; j++) {
        float u = (float)j * (1.f / FILTER_TABLE_N);
        float fc = FILTER_FC_MIN * fm_exp2f(u * FILTER_SPAN_OCT);
        float g = fm_tanf(FM_PI * fc / (float)FS);
        filter_g_table[j] = g / (1.f + g);
    }
    filter_tables_ready = 1;
}

FILTER_INLINE float filter_lookup_g(float u)
{
    if (u <= 0.f)
        return filter_g_table[0];
    if (u >= 1.f)
        return filter_g_table[FILTER_TABLE_N];
    float x = u * (float)FILTER_TABLE_N;
    int i = (int)x;
    float f = x - (float)i;
    return filter_g_table[i] + f * (filter_g_table[i + 1] - filter_g_table[i]);
}

FILTER_INLINE float filter_k35_k(float r)
{
    if (r <= 0.8f)
        return FILTER_K35_KMIN + 1.99f * r;
    return 1.602f + (FILTER_K35_KMAX - 1.602f) * ((r - 0.8f) * 5.f);
}

FILTER_INLINE float filter_ladder_k(float r)
{
    if (r <= 0.8f)
        return 4.f * r;
    return 3.2f + (FILTER_LADDER_KMAX - 3.2f) * ((r - 0.8f) * 5.f);
}

/* Coefficients for one control tick from log-frequency position u and
 * resonance r. c[7] layout:
 *   K35:    G, alpha0, beta_hpf1, beta_lpf2
 *   Ladder: G, alpha0, beta1, beta2, beta3, beta4, K */
FILTER_INLINE void filter_coeffs(float u, float res, int mode, float c[7])
{
    if (u < 0.f)
        u = 0.f;
    else if (u > 1.f)
        u = 1.f;
    if (res < 0.f)
        res = 0.f;
    else if (res > 1.f)
        res = 1.f;
    float G = filter_lookup_g(u);
    float om = 1.f - G;
    for (int i = 0; i < 7; i++)
        c[i] = 0.f;
    if (mode == FILTER_K35_MODE) {
        float K = filter_k35_k(res);
        c[0] = G;
        c[1] = 1.f / (1.f - K * G * om);
        c[2] = -om;
        c[3] = K * om * om;
        c[4] = K; /* HPF feedback input and auto-normalisation reference */
    } else {
        float K = filter_ladder_k(res);
        float G2 = G * G;
        float G3 = G2 * G;
        float G4 = G2 * G2;
        c[0] = G;
        c[1] = 1.f / (1.f + K * G4);
        c[2] = G3 * om;
        c[3] = G2 * om;
        c[4] = G * om;
        c[5] = om;
        c[6] = K;
    }
}

FILTER_INLINE float filter_sat(float x, float d, float g, float comp)
{
    if (d <= 0.f)
        return x;
    float a = g * x;
    float aa = fm_fabsf(a);
    float y;
    if (aa >= FILTER_SOFT_KNEE)
        y = a < 0.f ? -FILTER_SOFT_MAX : FILTER_SOFT_MAX;
    else
        y = a - a * a * a * (1.f / 12.f);
    return x + d * (y * comp - x);
}

/* Start a new note/voice: no crossfade, state is already zero. */
static void filter_start(Filter *f, int target)
{
    f->z[0] = f->z[1] = f->z[2] = f->z[3] = 0.f;
    for (int i = 0; i < 7; i++)
        f->c[i] = f->dc[i] = 0.f;
    f->drive = f->ddrive = 0.f;
    f->mode = (uint8_t)target;
    f->phase = FILTER_STEADY;
    f->fade = target ? 1.f : 0.f;
    f->dfade = 0.f;
    f->fresh = target ? 1 : 0;
    f->drain = 0;
    f->moving = 0;
}

/* Called once per control tick per voice, outside the audio sample loop.
 * target: 0 dry, 1 K35, 2 Ladder. u/res are the smoothed trough values.
 * drive_start/drive_end are the global control endpoints of this tick. */
static void filter_tick(Filter *f, int target, float u, float res,
                        float drive_start, float drive_end)
{
    if (f->fresh) {
        f->fresh = 0;
        if (f->mode) {
            float tgt[7];
            filter_coeffs(u, res, f->mode, tgt);
            for (int i = 0; i < 7; i++) {
                f->c[i] = tgt[i];
                f->dc[i] = 0.f;
            }
            f->fade = 1.f;
            f->dfade = 0.f;
            f->phase = FILTER_STEADY;
            f->drive = drive_start;
            float dd = drive_end - drive_start;
            f->ddrive = fm_fabsf(dd) < 1e-6f ? 0.f : dd * (1.f / TICK);
            f->moving = f->ddrive != 0.f;
        } else {
            f->fade = f->dfade = 0.f;
            f->phase = FILTER_STEADY;
            f->drive = drive_end;
            f->ddrive = 0.f;
            f->moving = 0;
        }
        return;
    }

    int restart = 0;
    if (f->phase == FILTER_OUT && f->fade <= 1e-5f) {
        if (target == 0) {
            f->mode = FILTER_OFF_MODE;
            f->phase = FILTER_STEADY;
            f->fade = f->dfade = 0.f;
        } else {
            f->mode = (uint8_t)target;
            f->phase = FILTER_IN;
            f->z[0] = f->z[1] = f->z[2] = f->z[3] = 0.f;
            f->fade = 0.f;
            restart = 1;
        }
    } else if (f->mode == FILTER_OFF_MODE) {
        if (target != 0) {
            f->mode = (uint8_t)target;
            f->phase = FILTER_IN;
            f->z[0] = f->z[1] = f->z[2] = f->z[3] = 0.f;
            f->fade = 0.f;
            restart = 1;
        }
    } else if (target != f->mode && (f->phase == FILTER_STEADY || f->phase == FILTER_IN)) {
        f->phase = FILTER_OUT;
    }

    if (f->mode == FILTER_OFF_MODE) {
        f->fade = f->dfade = 0.f;
        f->phase = FILTER_STEADY;
        f->drive = drive_end;
        f->ddrive = 0.f;
        f->moving = 0;
        return;
    }

    if (restart) {
        float tgt[7];
        filter_coeffs(u, res, f->mode, tgt);
        for (int i = 0; i < 7; i++) {
            f->c[i] = tgt[i];
            f->dc[i] = 0.f;
        }
    } else {
        float tgt[7];
        filter_coeffs(u, res, f->mode, tgt);
        for (int i = 0; i < 7; i++) {
            float diff = tgt[i] - f->c[i];
            if (fm_fabsf(diff) < 1e-7f) {
                f->c[i] = tgt[i];
                f->dc[i] = 0.f;
            } else {
                f->dc[i] = diff * (1.f / TICK);
            }
        }
    }

    if (f->phase == FILTER_IN) {
        if (f->fade >= 1.f - 1e-5f) {
            f->fade = 1.f;
            f->dfade = 0.f;
            f->phase = FILTER_STEADY;
        } else {
            float next = f->fade + FILTER_FADE_STEP;
            if (next > 1.f)
                next = 1.f;
            f->dfade = (next - f->fade) * (1.f / TICK);
        }
    } else if (f->phase == FILTER_OUT) {
        float next = f->fade - FILTER_FADE_STEP;
        if (next < 0.f)
            next = 0.f;
        f->dfade = (next - f->fade) * (1.f / TICK);
    } else {
        f->fade = 1.f;
        f->dfade = 0.f;
    }

    float dd = drive_end - f->drive;
    if (fm_fabsf(dd) < 1e-6f) {
        f->drive = drive_end;
        f->ddrive = 0.f;
    } else {
        f->ddrive = dd * (1.f / TICK);
    }
    int moving = f->ddrive != 0.f;
    int ncoef = f->mode == FILTER_K35_MODE ? 5 : 7;
    for (int i = 0; i < ncoef; i++)
        if (f->dc[i] != 0.f)
            moving = 1;
    f->moving = (uint8_t)moving;
}

/* Per-sample core, inlined into the RAM kernel. */
FILTER_INLINE float filter_sample(Filter *f, float x)
{
    float wet;
    if (f->mode == FILTER_K35_MODE) {
        float G = f->c[0], a0 = f->c[1], bh = f->c[2], bl = f->c[3], K = f->c[4];
        float z0 = f->z[0], z1 = f->z[1], z2 = f->z[2];
        float vn = (x - z0) * G;
        float y1 = vn + z0;
        z0 = vn + y1;
        float u = a0 * (y1 + bh * z2 + bl * z1);
        u = filter_sat(u, f->drive, FILTER_K35_SAT_G, FILTER_K35_SAT_COMP);
        vn = (u - z1) * G;
        float y = vn + z1;
        z1 = vn + y;
        float yk = K * y; /* Cmajor feeds K*LPF2 into HPF1, then normalises */
        vn = (yk - z2) * G;
        float lp = vn + z2;
        z2 = vn + lp;
        f->z[0] = z0;
        f->z[1] = z1;
        f->z[2] = z2;
        wet = y * FILTER_K35_OUT;
        if (f->moving) {
            f->c[0] += f->dc[0];
            f->c[1] += f->dc[1];
            f->c[2] += f->dc[2];
            f->c[3] += f->dc[3];
            f->c[4] += f->dc[4];
        }
    } else {
        float G = f->c[0], a0 = f->c[1], K = f->c[6];
        float b1 = f->c[2], b2 = f->c[3], b3 = f->c[4], b4 = f->c[5];
        float z0 = f->z[0], z1 = f->z[1], z2 = f->z[2], z3 = f->z[3];
        float sigma = b1 * z0 + b2 * z1 + b3 * z2 + b4 * z3;
        float u = (x - K * sigma) * a0;
        u = filter_sat(u, f->drive, FILTER_LADDER_SAT_G, FILTER_LADDER_SAT_COMP);
        float vn = (u - z0) * G;
        float lp1 = vn + z0;
        z0 = vn + lp1;
        vn = (lp1 - z1) * G;
        float lp2 = vn + z1;
        z1 = vn + lp2;
        vn = (lp2 - z2) * G;
        float lp3 = vn + z2;
        z2 = vn + lp3;
        vn = (lp3 - z3) * G;
        float lp4 = vn + z3;
        z3 = vn + lp4;
        f->z[0] = z0;
        f->z[1] = z1;
        f->z[2] = z2;
        f->z[3] = z3;
        wet = lp4 * FILTER_LADDER_OUT;
        if (f->moving) {
            f->c[0] += f->dc[0];
            f->c[1] += f->dc[1];
            f->c[2] += f->dc[2];
            f->c[3] += f->dc[3];
            f->c[4] += f->dc[4];
            f->c[5] += f->dc[5];
            f->c[6] += f->dc[6];
        }
    }

    float out;
    if (f->phase == FILTER_STEADY) {
        out = wet;
    } else {
        out = x + f->fade * (wet - x);
        f->fade += f->dfade;
    }
    if (f->moving)
        f->drive += f->ddrive;
    return out;
}
