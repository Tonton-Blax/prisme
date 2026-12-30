/* PRISME 03 lot 13.2 — Plate C, 22.05 kHz, from the read-only 13A study.
 * Only variant C is included: half-rate plate core and wet-only 15-tap FIR
 * decimation/interpolation. Algorithms and constants come from fx_reverb.c,
 * fx_reverb.h and fx_plate_template.h. No heap and no libm.
 *
 * The study wrapper used 65-frame local arrays. This integration uses 32-frame
 * chunks with scratch in the PLAT_POOL state, avoiding a large IRQ-stack copy.
 * Coefficient updates remain scheduled every 64 low-rate samples, exactly as
 * the reference's 128-high-rate-frame calls; tests compare every output float. */
#ifndef PRISME_FX_PLATE_H
#define PRISME_FX_PLATE_H

#include <stdint.h>
#include "fx_math.h"

#define PLATE22_PRE 284
#define PLATE22_AP0 97
#define PLATE22_AP1 141
#define PLATE22_AP2 187
#define PLATE22_AP3 242
#define PLATE22_L1_NOM 1305
#define PLATE22_L1_MAX 1636
#define PLATE22_L2_NOM 646
#define PLATE22_L2_MAX 812
#define PLATE22_R1_NOM 1451
#define PLATE22_R1_MAX 1818
#define PLATE22_R2_NOM 714
#define PLATE22_R2_MAX 896
#define PLATE22_TAPL_NOM 57
#define PLATE22_TAPL_CAP 64
#define PLATE22_TAPR_NOM 71
#define PLATE22_TAPR_CAP 80

typedef struct {
    float pre[PLATE22_PRE];
    float ap0[PLATE22_AP0];
    float ap1[PLATE22_AP1];
    float ap2[PLATE22_AP2];
    float ap3[PLATE22_AP3];
    float l1[PLATE22_L1_MAX];
    float l2[PLATE22_L2_MAX];
    float r1[PLATE22_R1_MAX];
    float r2[PLATE22_R2_MAX];
    float tapl[PLATE22_TAPL_CAP];
    float tapr[PLATE22_TAPR_CAP];
    int wpre, wap0, wap1, wap2, wap3;
    int wl1, wl2, wr1, wr2, wtapl, wtapr;
    float fb_l, fb_r;
    float lfo1, lfo2;
    float size, decay, tone;
    float tsize, tdecay, ttone;
    float a_tone, wet_norm;
} Plate22State;

#define PLATE_CHUNK 32
#define PLATE_LOW_BLOCK 64

typedef struct {
    Plate22State core;
    float din[15]; /* 15-tap anti-alias FIR history on the wet input */
    int din_w;
    int phase;     /* 0: decimated low-rate sample, 1: interpolated high rate */
    float ul[8];   /* low-rate wet history for 2x interpolation, L */
    float ur[8];
    float mix, tmix;
    int low_count; /* low-rate position within the reference 64-sample block */
    float inlow[PLATE_CHUNK / 2], wl[PLATE_CHUNK / 2], wr[PLATE_CHUNK / 2];
} FxReverbPlateHalf;

_Static_assert(sizeof(Plate22State) == 25120, "Plate C core matches the 13A study");
_Static_assert(sizeof(FxReverbPlateHalf) == 25456, "Plate C state plus chunked scratch");

#define PLATE_AP_G0 0.70f
#define PLATE_AP_G1 0.66f
#define PLATE_AP_G2 0.62f
#define PLATE_AP_G3 0.58f
#define PLATE_TAP_G 0.55f
#define PLATE_SIZE_K 0.00035f
#define PLATE_PARAM_K 0.0015f
#define PLATE_WET_GAIN 1.0f
#define PLATE_FS 22050.f
#define REV_K 0.0015f
#define REV_PLATE22_TRIM 1.24f

static inline __attribute__((always_inline)) float plate22_tone_coeff(float tone)
{
    float fc = 800.f * fx_exp2f(4.5f * tone);
    float k = (FX_TWO_PI / PLATE_FS) * 1.44269504089f;
    return fx_clampf(1.f - fx_exp2f(-fc * k), 0.01f, 0.995f);
}

static void plate22_init(Plate22State *s, float size, float decay, float tone)
{
    float g;
    *s = (Plate22State){0};
    s->tsize = s->size = fx_clampf(size, 0.f, 1.f);
    s->tdecay = s->decay = fx_clampf(decay, 0.f, 1.f);
    s->ttone = s->tone = fx_clampf(tone, 0.f, 1.f);
    g = 0.30f + 0.655f * s->decay;
    s->a_tone = plate22_tone_coeff(s->tone);
    s->wet_norm = fx_sqrtf(1.f - g * g);
    s->lfo1 = 0.f;
    s->lfo2 = 0.37f;
}

static void plate22_set(Plate22State *s, float size, float decay, float tone)
{
    s->tsize = fx_clampf(size, 0.f, 1.f);
    s->tdecay = fx_clampf(decay, 0.f, 1.f);
    s->ttone = fx_clampf(tone, 0.f, 1.f);
}

/* update is true only at the same low-rate positions where the study's
 * 128-high-rate-frame wrapper entered plate22_process. */
static void PLAT_RAM_CODE plate22_process(Plate22State *s, const float *in, float *wl, float *wr, int n, int update)
{
    const float inc1 = 0.61f / PLATE_FS;
    const float inc2 = 0.79f / PLATE_FS;
    float *pre = s->pre, *ap0 = s->ap0, *ap1 = s->ap1, *ap2 = s->ap2, *ap3 = s->ap3;
    float *l1 = s->l1, *l2 = s->l2, *r1 = s->r1, *r2 = s->r2;
    float *tapl = s->tapl, *tapr = s->tapr;
    for (int off = 0; off < n; off += 128) {
        int m = n - off > 128 ? 128 : n - off;
        if (update) {
            float a_target = plate22_tone_coeff(s->tone);
            float g_now = 0.30f + 0.655f * s->decay;
            float norm_target = fx_sqrtf(1.f - g_now * g_now);
            s->a_tone += (a_target - s->a_tone) * 0.25f;
            s->wet_norm += (norm_target - s->wet_norm) * 0.25f;
        }
        /* Keep the low-rate delay state in locals across the block: wl/wr
         * writes (and the delay arrays) may alias s, otherwise forcing a
         * reload/store of every field on each sample. Same arithmetic. */
        int wpre = s->wpre, wap0 = s->wap0, wap1 = s->wap1, wap2 = s->wap2, wap3 = s->wap3;
        int wl1 = s->wl1, wl2 = s->wl2, wr1 = s->wr1, wr2 = s->wr2;
        int wtapl = s->wtapl, wtapr = s->wtapr;
        float size = s->size, decay = s->decay, tone = s->tone;
        float tsize = s->tsize, tdecay = s->tdecay, ttone = s->ttone;
        float fb_l = s->fb_l, fb_r = s->fb_r, lfo1 = s->lfo1, lfo2 = s->lfo2;
        float a_tone = s->a_tone, wet_norm = s->wet_norm;
        for (int k = 0; k < m; k++) {
            int i = off + k;
            int wi;
            float scale, g, pre_delay, d, lin, rin, a, b, td, v, aps;
            float lout, rout, d1, d2, lt1, rt1, wet_l, wet_r;

            size = fx_smooth(size, tsize, PLATE_SIZE_K);
            decay = fx_smooth(decay, tdecay, PLATE_PARAM_K);
            tone = fx_smooth(tone, ttone, PLATE_PARAM_K);

            scale = 0.55f + 0.70f * size;
            g = 0.30f + 0.655f * decay;
            pre_delay = (0.5f + 12.f * size) * (PLATE_FS * 0.001f);
            d1 = (float)PLATE22_L1_NOM * scale;
            d2 = (float)PLATE22_L2_NOM * scale;

            pre[wpre] = in[i];
            d = fx_read_ring_fast(pre, wpre, PLATE22_PRE, pre_delay);
            if (++wpre >= PLATE22_PRE)
                wpre = 0;
            d = fx_allpass_fixed(ap0, &wap0, PLATE22_AP0, PLATE_AP_G0, d);
            d = fx_allpass_fixed(ap1, &wap1, PLATE22_AP1, PLATE_AP_G1, d);
            d = fx_allpass_fixed(ap2, &wap2, PLATE22_AP2, PLATE_AP_G2, d);
            d = fx_allpass_fixed(ap3, &wap3, PLATE22_AP3, PLATE_AP_G3, d);
            d = fx_flush(d);

            lin = fx_flush(d + g * fb_r);
            wi = wl1;
            l1[wi] = lin;
            lt1 = fx_read_ring_fast(l1, wi, PLATE22_L1_MAX, d1 * 0.18f);
            a = fx_read_ring_fast(l1, wi, PLATE22_L1_MAX, d1);
            if (++wi >= PLATE22_L1_MAX)
                wi = 0;
            wl1 = wi;

            td = (float)PLATE22_TAPL_NOM + 2.5f * fx_sin_turn_unit(lfo1);
            td = fx_read_ring_fast(tapl, wtapl, PLATE22_TAPL_CAP, td);
            v = fx_flush(a + PLATE_TAP_G * td);
            tapl[wtapl] = v;
            if (++wtapl >= PLATE22_TAPL_CAP)
                wtapl = 0;
            aps = fx_flush(td - PLATE_TAP_G * v);

            wi = wl2;
            l2[wi] = aps;
            lout = fx_flush(fx_read_ring_fast(l2, wi, PLATE22_L2_MAX, d2));
            if (++wi >= PLATE22_L2_MAX)
                wi = 0;
            wl2 = wi;

            rin = fx_flush(d + g * fb_l);
            wi = wr1;
            r1[wi] = rin;
            rt1 = fx_read_ring_fast(r1, wi, PLATE22_R1_MAX, (float)PLATE22_R1_NOM * scale * 0.18f);
            b = fx_read_ring_fast(r1, wi, PLATE22_R1_MAX, (float)PLATE22_R1_NOM * scale);
            if (++wi >= PLATE22_R1_MAX)
                wi = 0;
            wr1 = wi;

            td = (float)PLATE22_TAPR_NOM + 2.5f * fx_sin_turn_unit(lfo2);
            td = fx_read_ring_fast(tapr, wtapr, PLATE22_TAPR_CAP, td);
            v = fx_flush(b + PLATE_TAP_G * td);
            tapr[wtapr] = v;
            if (++wtapr >= PLATE22_TAPR_CAP)
                wtapr = 0;
            aps = fx_flush(td - PLATE_TAP_G * v);

            wi = wr2;
            r2[wi] = aps;
            rout = fx_flush(fx_read_ring_fast(r2, wi, PLATE22_R2_MAX, (float)PLATE22_R2_NOM * scale));
            if (++wi >= PLATE22_R2_MAX)
                wi = 0;
            wr2 = wi;

            wet_l = fx_flush(0.35f * lt1 + 0.94f * lout);
            wet_r = fx_flush(0.35f * rt1 + 0.94f * rout);

            fb_l += a_tone * (lout - fb_l);
            fb_r += a_tone * (rout - fb_r);
            fb_l = fx_flush(fb_l);
            fb_r = fx_flush(fb_r);

            lfo1 += inc1;
            if (lfo1 >= 1.f)
                lfo1 -= 1.f;
            lfo2 += inc2;
            if (lfo2 >= 1.f)
                lfo2 -= 1.f;

            wl[i] = wet_l * wet_norm * PLATE_WET_GAIN;
            wr[i] = wet_r * wet_norm * PLATE_WET_GAIN;
        }
        s->wpre = wpre; s->wap0 = wap0; s->wap1 = wap1; s->wap2 = wap2; s->wap3 = wap3;
        s->wl1 = wl1; s->wl2 = wl2; s->wr1 = wr1; s->wr2 = wr2;
        s->wtapl = wtapl; s->wtapr = wtapr;
        s->size = size; s->decay = decay; s->tone = tone;
        s->fb_l = fb_l; s->fb_r = fb_r; s->lfo1 = lfo1; s->lfo2 = lfo2;
        s->a_tone = a_tone; s->wet_norm = wet_norm;
    }
}

static float rev_clamp(float x)
{
    return x < 0.f ? 0.f : x > 1.f ? 1.f : x;
}

/* 15-tap Hamming-windowed sinc, fc = 8.5 kHz at 44.1 kHz, DC gain 1.
 * It filters only the wet input and the wet zero-insertion output. */
static const float half_fir[15] = {
    0.0029420101f, 0.0055213233f, -0.0036283336f, -0.0343877852f,
    -0.0320416668f, 0.0863764336f, 0.2832364432f, 0.3839631506f,
    0.2832364432f, 0.0863764336f, -0.0320416668f, -0.0343877852f,
    -0.0036283336f, 0.0055213233f, 0.0029420101f
};

static void fx_reverb_plate_half_init(FxReverbPlateHalf *s, float size, float decay, float tone, float mix)
{
    *s = (FxReverbPlateHalf){0};
    s->mix = s->tmix = rev_clamp(mix);
    plate22_init(&s->core, size, decay, tone);
}

static void fx_reverb_plate_half_set(FxReverbPlateHalf *s, float size, float decay, float tone, float mix)
{
    plate22_set(&s->core, size, decay, tone);
    s->tmix = rev_clamp(mix);
}

static void PLAT_RAM_CODE fx_reverb_plate_half_process(FxReverbPlateHalf *s, float *l, float *r, int n)
{
    /* The engine calls with TICK=32; 128-frame reference calls are four chunks.
     * All arrays reside in s (PLAT_POOL in production), not on the IRQ stack. */
    float *din = s->din, *ul = s->ul, *ur = s->ur, *inlow = s->inlow, *wl = s->wl, *wr = s->wr;
    int dw = s->din_w, ph = s->phase, low_count = s->low_count;
    float mix = s->mix, tmix = s->tmix;
    for (int off = 0; off < n; off += PLATE_CHUNK) {
        int m = n - off > PLATE_CHUNK ? PLATE_CHUNK : n - off;
        int nlow = 0;
        int update = low_count == 0;
        for (int k = 0; k < m; k++) {
            float mono = 0.5f * (l[off + k] + r[off + k]);
            din[dw] = mono;
            if (ph == 0) {
                float y = 0.f;
                int j = 0;
                for (; j <= dw; j++)
                    y += half_fir[j] * din[dw - j];
                for (; j < 15; j++)
                    y += half_fir[j] * din[dw - j + 15];
                inlow[nlow++] = y;
                if (++low_count >= PLATE_LOW_BLOCK)
                    low_count = 0;
            }
            if (++dw >= 15)
                dw = 0;
            ph ^= 1;
        }
        plate22_process(&s->core, inlow, wl, wr, nlow, update);

        int li = 0;
        for (int k = 0; k < m; k++) {
            float wetL, wetR, dryL = l[off + k], dryR = r[off + k];
            if (ph == 0) {
                for (int j = 7; j > 0; j--) {
                    ul[j] = ul[j - 1];
                    ur[j] = ur[j - 1];
                }
                ul[0] = wl[li];
                ur[0] = wr[li];
                li++;
                {
                    float yl = 0.f, yr = 0.f;
                    for (int j = 0; j < 8; j++) {
                        yl += half_fir[2 * j] * ul[j];
                        yr += half_fir[2 * j] * ur[j];
                    }
                    wetL = 2.f * yl;
                    wetR = 2.f * yr;
                }
            } else {
                float yl = 0.f, yr = 0.f;
                for (int j = 0; j < 7; j++) {
                    yl += half_fir[2 * j + 1] * ul[j];
                    yr += half_fir[2 * j + 1] * ur[j];
                }
                wetL = 2.f * yl;
                wetR = 2.f * yr;
            }
            mix = fx_smooth(mix, tmix, REV_K);
            if (mix <= 0.f) {
                l[off + k] = dryL;
                r[off + k] = dryR;
            } else {
                l[off + k] = dryL * (1.f - mix) + wetL * REV_PLATE22_TRIM * mix;
                r[off + k] = dryR * (1.f - mix) + wetR * REV_PLATE22_TRIM * mix;
            }
            ph ^= 1;
        }
    }
    s->din_w = dw;
    s->phase = ph;
    s->low_count = low_count;
    s->mix = mix;
}

#endif
