/*
 * PRISME — splash « Signal » : moteur de dessin procédural (lot 8A).
 *
 * Entier 32 bits uniquement (Q4 pour les sous-pixels, Q15 pour sin/cos via une
 * table d'un quart de cercle de 65 entrées). Aucun appel à libm, aucune division
 * 64 bits, aucun malloc, aucune variable globale/statique mutable, aucun tampon
 * image : chaque primitive émet des segments horizontaux via io->rect, bornés à
 * la bande courante. L'appelant réutilise donc librement le tampon 240 x 64 et
 * les primitives cv_begin / cv_rect / cv_blit du panneau (gfx.c / display.h).
 */
#include "prisme_splash.h"

#define Q4(x) ((int32_t)(x) * 16)
#define BRAD(deg) ((uint16_t)(((uint32_t)(deg) * 65536u + 180u) / 360u))

/* Centre graphique de l'emblème (axe des modules, des arcs et du bus de signal). */
#define CX0 120
#define CY0 86

/* Prisme isocèle 88 x 88 (base 88 px, hauteur 88 px : ratio 1:1 proche de la référence,
 * pentes ±2 exactes), sommets nets sans pastilles pour préserver la netteté du triangle. */
#define PA_X 120
#define PA_Y 30
#define PB_X 76
#define PB_Y 118
#define PC_X 164
#define PC_Y 118
/* Deux points-opérateurs ivoire exactement sur les flancs à y = 86 :
 * P1 = (92,86) atteint par l'onde à 120 ms ; P2 = (148,86) relié puis origine de la sortie. */
#define P1_X 92
#define P1_Y 86
#define P2_X 148
#define P2_Y 86

/* Mot-symbole PRISME : capitales géométriques de 30 px, graisse 6 px. */
#define WORD_Y 182
#define WORD_H 30
#define WORD_T 6

/* Ondes pré-échantillonnées (enveloppe de cosinus surélevé, pas de libm). */
static const int16_t WAVE_IN[][2] = {
    {22, 86}, {28, 86}, {32, 84}, {36, 80}, {40, 74}, {44, 68}, {48, 62}, {52, 59}, {56, 59}, {60, 62}, {64, 68}, {68, 74}, {72, 80}, {76, 84}, {80, 86}, {92, 86}
};
#define N_WAVE_IN ((int)(sizeof(WAVE_IN) / sizeof(WAVE_IN[0])))

static const int16_t WAVE_OUT[][2] = {
    {148, 86}, {160, 86}, {164, 88}, {168, 92}, {172, 98}, {176, 104}, {180, 110}, {184, 113}, {188, 113}, {192, 110}, {196, 104}, {200, 98}, {204, 92}, {208, 88}, {212, 86}, {218, 86}
};
#define N_WAVE_OUT ((int)(sizeof(WAVE_OUT) / sizeof(WAVE_OUT[0])))

/* Fil ivoire : part de P1, rejoint l'apex A puis P2 (sur A-C), atteint C et B et
 * revient exactement à P1 (prisme fermé à 360 ms, périmètre parcouru à vitesse constante). */
static const int16_t THREAD[][2] = {
    {P1_X, P1_Y}, {PA_X, PA_Y}, {PC_X, PC_Y}, {PB_X, PB_Y}, {P1_X, P1_Y}
};
#define N_THREAD ((int)(sizeof(THREAD) / sizeof(THREAD[0])))

static const int16_t ARC_R[4] = {52, 58, 64, 70};
#define ARC_SPAN BRAD(64)
#define ARC_SPAN_MIN BRAD(14) /* ouverture minimale lisible : évite les micro-secteurs en pointillés */
#define ARC_A0 BRAD(288)
#define ARC_B_END BRAD(172)

#define ARC_HALF_W 24           /* 1,5 px en Q4 -> trait d'arcs 3 px */
#define THREAD_HALF_W 32        /* 2 px en Q4 -> trait de fil 4 px */
#define WAVE_HALF_W 32          /* 2 px en Q4 -> trait d'onde 4 px */

/* S géométrique : centre-line lissée (31 points entiers), tracé en tube de rayon 3 px. */
static const int16_t GLYPH_S_PTS[][2] = {
    {20, 7}, {19, 6}, {17, 4}, {15, 4}, {13, 3}, {10, 3}, {8, 4}, {6, 5}, {4, 6}, {3, 9}, {3, 10}, {5, 12}, {7, 13}, {9, 14}, {10, 14}, {12, 15}, {14, 15}, {15, 16}, {17, 16}, {19, 18}, {21, 19}, {21, 21}, {20, 23}, {18, 25}, {16, 26}, {13, 27}, {11, 27}, {8, 26}, {6, 26}, {4, 24}, {3, 23}
};
#define N_GLYPH_S ((int)(sizeof(GLYPH_S_PTS) / sizeof(GLYPH_S_PTS[0])))

/* Table sinus quart de cercle Q15 : round(32767 * sin(pi/2 * i / 64)), i = 0..64. */
static const int16_t SIN_Q[65] = {
    0, 804, 1608, 2410, 3212,
    4011, 4808, 5602, 6393, 7179,
    7962, 8739, 9512, 10278, 11039,
    11793, 12539, 13279, 14010, 14732,
    15446, 16151, 16846, 17530, 18204,
    18868, 19519, 20159, 20787, 21403,
    22005, 22594, 23170, 23731, 24279,
    24811, 25329, 25832, 26319, 26790,
    27245, 27683, 28105, 28510, 28898,
    29268, 29621, 29956, 30273, 30571,
    30852, 31113, 31356, 31580, 31785,
    31971, 32137, 32285, 32412, 32521,
    32609, 32678, 32728, 32757, 32767
};

/* Math et primitives entières (Q4 / Q15) */
static int32_t div_floor_i(int32_t a, int32_t b)
{
    int32_t q = a / b, r = a % b;
    if (r != 0 && ((r < 0) != (b < 0)))
        q--;
    return q;
}

static int32_t div_ceil_i(int32_t a, int32_t b)
{
    return -div_floor_i(-a, b);
}

static int32_t imin(int32_t a, int32_t b) { return a < b ? a : b; }
static int32_t imax(int32_t a, int32_t b) { return a > b ? a : b; }

static uint32_t isqrt32(uint32_t n)
{
    uint32_t root = 0, bit = 1u << 30;
    while (bit > n)
        bit >>= 2;
    while (bit != 0) {
        if (n >= root + bit) {
            n -= root + bit;
            root = (root >> 1) + bit;
        } else {
            root >>= 1;
        }
        bit >>= 2;
    }
    return root;
}

/* Sinus Q15 d'un angle en brads (uint16_t : 65536 = tour complet). */
static int32_t sin_q15(uint16_t a)
{
    uint32_t quad = a >> 14, off = a & 0x3FFFu;
    uint32_t i, pos;
    int32_t v0, v1;
    if (quad == 1u || quad == 3u)
        off = 0x4000u - off;
    i = off >> 8;                       /* 0..64 */
    if (i >= 64u) {
        v0 = SIN_Q[64];
    } else {
        pos = off & 0xFFu;
        v0 = SIN_Q[i];
        v1 = SIN_Q[i + 1u];
        v0 = v0 + (int32_t)(((v1 - v0) * (int32_t)pos) >> 8);
    }
    if (quad == 2u || quad == 3u)
        v0 = -v0;
    return v0;
}

static void sincos_q15(uint16_t a, int32_t *s, int32_t *c)
{
    *s = sin_q15(a);
    *c = sin_q15((uint16_t)(a + 0x4000u));
}

/* Lissage smoothstep 3t²-2t³ : entrée/sortie Q16 dans [0, 65536]. */
static uint32_t ease_smooth(uint32_t t)
{
    uint32_t u, u2, v;
    if (t >= 65536u)
        return 65536u;
    u = t >> 6;                         /* 0..1023 (Q10) */
    u2 = u * u;                         /* <= 2^20 */
    v = u2 * (3072u - 2u * u);          /* <= 2^30 */
    return v >> 14;                     /* 0..65536 (Q16 sur 32 bits) */
}

static uint32_t progress_ms(uint32_t ms, uint32_t t0, uint32_t t1, int smooth)
{
    uint32_t p;
    if (ms <= t0)
        return 0;
    if (ms >= t1)
        return 65536u;
    p = ((ms - t0) * 65536u) / (t1 - t0);
    return smooth ? ease_smooth(p) : p;
}

/* ------------------------------------------------------------------ */
/* Régions de découpage et émission de segments                        */
/* ------------------------------------------------------------------ */

typedef struct {
    const prisme_splash_io *io;
    int x0, y0, x1, y1;                 /* demi-ouvert [x0,x1) x [y0,y1) */
} ctx_t;

static void sub_clip(ctx_t *r, const ctx_t *src, int x0, int y0, int x1, int y1)
{
    r->io = src->io;
    r->x0 = imax(src->x0, x0);
    r->y0 = imax(src->y0, y0);
    r->x1 = imin(src->x1, x1);
    r->y1 = imin(src->y1, y1);
}

static void emit_row(const ctx_t *c, int y, int32_t xa, int32_t xb, uint16_t color)
{
    /* xa, xb inclusifs, en pixels écran */
    int x0 = (int)imax(xa, c->x0), x1 = (int)imin(xb, c->x1 - 1);
    if (y < c->y0 || y >= c->y1 || x0 > x1)
        return;
    c->io->rect(c->io->ctx, x0, y, x1 - x0 + 1, 1, color);
}

static void box(const ctx_t *c, int x, int y, int w, int h, uint16_t color)
{
    int x0 = (int)imax(x, c->x0), y0 = (int)imax(y, c->y0);
    int x1 = (int)imin(x + w, c->x1), y1 = (int)imin(y + h, c->y1);
    if (x0 >= x1 || y0 >= y1)
        return;
    c->io->rect(c->io->ctx, x0, y0, x1 - x0, y1 - y0, color);
}

/* Applique A*X <= B à l'intervalle [lo, hi] (Q4). Met *ok = 0 si vide. */
static void bound_le(int32_t A, int32_t B, int32_t *lo, int32_t *hi, int *ok)
{
    int32_t b;
    if (!*ok)
        return;
    if (A == 0) {
        if (B < 0)
            *ok = 0;
        return;
    }
    if (A > 0) {
        b = div_floor_i(B, A);
        if (b < *hi)
            *hi = b;
    } else {
        b = div_ceil_i(B, A);
        if (b > *lo)
            *lo = b;
    }
    if (*lo > *hi)
        *ok = 0;
}

static void q4_bounds_to_px(int32_t lo_q4, int32_t hi_q4, int32_t *px0, int32_t *px1)
{
    /* Centres de pixels : 16*px + 8 dans [lo_q4, hi_q4] */
    *px0 = div_ceil_i(lo_q4 - 8, 16);
    *px1 = div_floor_i(hi_q4 - 8, 16);
}

/* Cercle plein (cx, cy, r en Q4). Règle du centre de pixel : distance <= r. */
static void circle_q4(const ctx_t *c, int32_t cx, int32_t cy, int32_t r, uint16_t color)
{
    int y, y_lo, y_hi;
    int32_t r2;
    if (r <= 0)
        return;
    r2 = r * r;
    y_lo = (int)imax(c->y0, div_ceil_i(cy - r - 8, 16));
    y_hi = (int)imin(c->y1 - 1, div_floor_i(cy + r - 8, 16));
    for (y = y_lo; y <= y_hi; y++) {
        int32_t dy = (int32_t)(16 * y + 8) - cy;
        int32_t rem = r2 - dy * dy;
        int32_t dx, xa, xb;
        if (rem < 0)
            continue;
        dx = (int32_t)isqrt32((uint32_t)rem);
        q4_bounds_to_px(cx - dx, cx + dx, &xa, &xb);
        emit_row(c, y, xa, xb, color);
    }
}

static void circle_px(const ctx_t *c, int cx, int cy, int r, uint16_t color)
{
    circle_q4(c, Q4(cx), Q4(cy), Q4(r), color);
}

/* Secteur d'anneau convexe (0 < sweep <= 180° = 32768 brads), dans le sens horaire
 * (angles écran : 0 = droite, 90° = bas, 180° = gauche, 270° = haut). */
static void ring_chunk(const ctx_t *c, int32_t cx, int32_t cy, int32_t ro, int32_t ri,
                       uint16_t a0, uint32_t sweep, uint16_t color)
{
    int32_t u0x, u0y, u1x, u1y;
    int y, y_lo, y_hi;
    int32_t ro2, ri2;

    if (sweep == 0 || ro <= ri || ro <= 0)
        return;
    if (sweep > 32768u)
        sweep = 32768u;
    sincos_q15(a0, &u0y, &u0x);
    sincos_q15((uint16_t)(a0 + sweep), &u1y, &u1x);
    ro2 = ro * ro;
    ri2 = ri * ri;

    y_lo = (int)imax(c->y0, div_ceil_i(cy - ro - 8, 16));
    y_hi = (int)imin(c->y1 - 1, div_floor_i(cy + ro - 8, 16));
    for (y = y_lo; y <= y_hi; y++) {
        int32_t dy = (int32_t)(16 * y + 8) - cy;
        int32_t rem = ro2 - dy * dy;
        int32_t xo, lo, hi, xa, xb;
        int ok = 1;
        if (rem < 0)
            continue;
        xo = (int32_t)isqrt32((uint32_t)rem);
        lo = cx - xo;
        hi = cx + xo;

        /* cross(u0, p) = u0x*dy - u0y*dx >= 0  <=>  u0y*dx <= u0x*dy */
        /* En X absolu : u0y*X <= u0x*dy + u0y*cx */
        bound_le(u0y, u0x * dy + u0y * cx, &lo, &hi, &ok);
        /* cross(u1, p) <= 0 <=> u1x*dy - u1y*dx <= 0 <=> -u1y*dx <= -u1x*dy
         * <=> u1y*X >= u1x*dy + u1y*cx  <=>  -u1y*X <= -(u1x*dy + u1y*cx) */
        bound_le(-u1y, -(u1x * dy + u1y * cx), &lo, &hi, &ok);
        if (!ok)
            continue;

        q4_bounds_to_px(lo, hi, &xa, &xb);
        if (ri > 0 && ri * ri > dy * dy) {
            int32_t xi = (int32_t)isqrt32((uint32_t)(ri2 - dy * dy));
            int32_t hx0, hx1;
            q4_bounds_to_px(cx - xi + 1, cx + xi - 1, &hx0, &hx1);
            /* Trou intérieur strictement exclu sur [hx0, hx1] */
            if (hx0 <= hx1) {
                emit_row(c, y, xa, imin(xb, hx0 - 1), color);
                emit_row(c, y, imax(xa, hx1 + 1), xb, color);
            } else {
                emit_row(c, y, xa, xb, color);
            }
        } else {
            emit_row(c, y, xa, xb, color);
        }
    }
}

static void ring_sector_q4(const ctx_t *c, int32_t cx, int32_t cy, int32_t ro, int32_t ri,
                           uint16_t a0, uint32_t sweep, uint16_t color)
{
    if (sweep == 0)
        return;
    if (sweep > 65535u)
        sweep = 65535u;
    while (sweep > 0) {
        uint32_t sw = sweep > 32768u ? 32768u : sweep;
        ring_chunk(c, cx, cy, ro, ri, a0, sw, color);
        a0 = (uint16_t)(a0 + sw);
        sweep -= sw;
    }
}

/* Segment épais à bouts plats (demi-largeur r en Q4), intervalle exact par ligne. */
static void seg_butt_q4(const ctx_t *c, int32_t x0, int32_t y0, int32_t x1, int32_t y1,
                        int32_t r, uint16_t color)
{
    int32_t dx = x1 - x0, dy = y1 - y0;
    uint32_t l2 = (uint32_t)(dx * dx + dy * dy);
    int32_t l, rl;
    int y, y_lo, y_hi;
    if (l2 == 0) {
        circle_q4(c, x0, y0, r, color);
        return;
    }
    l = (int32_t)isqrt32(l2);
    rl = r * l;                         /* Q8 */
    y_lo = (int)imax(c->y0, (int)div_ceil_i(imin(y0, y1) - r - 8, 16));
    y_hi = (int)imin(c->y1 - 1, (int)div_floor_i(imax(y0, y1) + r - 8, 16));
    for (y = y_lo; y <= y_hi; y++) {
        int32_t Y = (int32_t)(16 * y + 8);
        int32_t lo = -32768, hi = 32767;
        int ok = 1;
        /* Distance perpendiculaire : |dy*(X-x0) - dx*(Y-y0)| <= r*L
         * ->  dy*X <= r*L + dy*x0 + dx*(Y-y0) */
        bound_le(dy, rl + dy * x0 + dx * (Y - y0), &lo, &hi, &ok);
        /* -> -dy*X <= r*L - dy*x0 - dx*(Y-y0) */
        bound_le(-dy, rl - dy * x0 - dx * (Y - y0), &lo, &hi, &ok);
        /* Projection longitudinale dans [0, L²] :
         * dx*(X-x0) + dy*(Y-y0) <= L²  ->  dx*X <= L² + dx*x0 - dy*(Y-y0) */
        bound_le(dx, (int32_t)l2 + dx * x0 - dy * (Y - y0), &lo, &hi, &ok);
        /* >= 0  ->  -dx*X <= dy*(Y-y0) - dx*x0 */
        bound_le(-dx, dy * (Y - y0) - dx * x0, &lo, &hi, &ok);
        if (ok) {
            int32_t xa, xb;
            q4_bounds_to_px(lo, hi, &xa, &xb);
            emit_row(c, y, xa, xb, color);
        }
    }
}

/* Segment à bouts ronds : stade = rectangle orienté + deux disques. */
static void seg_round_q4(const ctx_t *c, int32_t x0, int32_t y0, int32_t x1, int32_t y1,
                         int32_t r, uint16_t color)
{
    seg_butt_q4(c, x0, y0, x1, y1, r, color);
    circle_q4(c, x0, y0, r, color);
    circle_q4(c, x1, y1, r, color);
}

/* Quadrilatère convexe (sommets Q4 dans l'ordre horaire à l'écran). */
static void quad_q4(const ctx_t *c, const int32_t v[8], uint16_t color)
{
    int32_t y_min = v[1], y_max = v[1];
    int i, y, y_lo, y_hi;
    for (i = 1; i < 4; i++) {
        y_min = imin(y_min, v[2 * i + 1]);
        y_max = imax(y_max, v[2 * i + 1]);
    }
    y_lo = (int)imax(c->y0, div_ceil_i(y_min - 8, 16));
    y_hi = (int)imin(c->y1 - 1, div_floor_i(y_max - 8, 16));
    for (y = y_lo; y <= y_hi; y++) {
        int32_t Y = (int32_t)(16 * y + 8);
        int32_t lo = -32768, hi = 32767;
        int ok = 1;
        for (i = 0; i < 4 && ok; i++) {
            int j = (i + 1) & 3;
            int32_t x0 = v[2 * i], y0 = v[2 * i + 1];
            int32_t dx = v[2 * j] - x0, dy = v[2 * j + 1] - y0;
            /* Sens horaire écran : intérieur où cross(edge, P - v0) >= 0
             * <=> dy*X <= dx*(Y - y0) + dy*x0 */
            bound_le(dy, dx * (Y - y0) + dy * x0, &lo, &hi, &ok);
        }
        if (ok) {
            int32_t xa, xb;
            q4_bounds_to_px(lo, hi, &xa, &xb);
            emit_row(c, y, xa, xb, color);
        }
    }
}

/* ------------------------------------------------------------------ */
/* Polylignes progressives à vitesse linéaire constante                */
/* ------------------------------------------------------------------ */

/* Dessine la fraction p_q16 de la polyligne pts[0..n-1] (coordonnées pixels). */
static void polyline_q4(const ctx_t *c, const int16_t pts[][2], int n, int32_t half_w_q4,
                        uint32_t p_q16, uint16_t color)
{
    int32_t len[16];
    int32_t total = 0;
    uint32_t target, acc = 0;
    int i;
    if (n < 2 || p_q16 == 0)
        return;
    if (n > 16)
        n = 16;
    for (i = 0; i < n - 1; i++) {
        int32_t dx = Q4(pts[i + 1][0]) - Q4(pts[i][0]);
        int32_t dy = Q4(pts[i + 1][1]) - Q4(pts[i][1]);
        len[i] = (int32_t)isqrt32((uint32_t)(dx * dx + dy * dy));
        total += len[i];
    }
    if (total <= 0)
        return;
    target = ((uint32_t)total * (uint32_t)p_q16) >> 16; /* produit < 2^28 */
    for (i = 0; i < n - 1; i++) {
        int32_t x0 = Q4(pts[i][0]), y0 = Q4(pts[i][1]);
        int32_t x1 = Q4(pts[i + 1][0]), y1 = Q4(pts[i + 1][1]);
        uint32_t next = acc + (uint32_t)len[i];
        if (target >= next) {
            seg_round_q4(c, x0, y0, x1, y1, half_w_q4, color);
        } else if (target > acc && len[i] > 0) {
            int32_t rem = (int32_t)(target - acc);
            int32_t ex = x0 + (int32_t)(((x1 - x0) * rem) / len[i]);
            int32_t ey = y0 + (int32_t)(((y1 - y0) * rem) / len[i]);
            seg_round_q4(c, x0, y0, ex, ey, half_w_q4, color);
            break;
        } else {
            break;
        }
        acc = next;
    }
}

/* ------------------------------------------------------------------ */
/* Modules Bauhaus statiques (présents dès la première image)          */
/* ------------------------------------------------------------------ */


/* ------------------------------------------------------------------ */
/* Modules et éléments statiques                                       */
/* ------------------------------------------------------------------ */

static void draw_modules(const ctx_t *c)
{
    static const int qcx[4] = {70, 170, 70, 170};
    static const int qcy[4] = {36, 36, 136, 136};
    static const uint16_t a0[4] = {BRAD(0), BRAD(90), BRAD(270), BRAD(180)};
    static const uint16_t col[4] = {PRISME_C_OCHRE, PRISME_C_BRICK, PRISME_C_BRICK, PRISME_C_OCHRE};
    static const int nx[4] = {91, 149, 91, 149};
    static const int ny[4] = {54, 54, 118, 118};
    int i;
    for (i = 0; i < 4; i++) {
        int x0 = (i & 1) ? 122 : 70;
        int y0 = (i >= 2) ? 88 : 36;
        ctx_t t;
        sub_clip(&t, c, x0, y0, x0 + 48, y0 + 48);
        if (t.x0 >= t.x1 || t.y0 >= t.y1)
            continue;
        ring_sector_q4(&t, Q4(qcx[i]), Q4(qcy[i]), Q4(56), 0, a0[i], 16384u, col[i]);
        circle_px(c, nx[i], ny[i], 11, PRISME_C_INK);
    }
}

static void draw_nodes(const ctx_t *c)
{
    circle_px(c, P1_X, P1_Y, 5, PRISME_C_IVORY);
    circle_px(c, P2_X, P2_Y, 5, PRISME_C_IVORY);
}

/* ------------------------------------------------------------------ */
/* Mot-symbole sur mesure : PRISME (capitales géométriques rétro)       */
/* ------------------------------------------------------------------ */

static void glyph_P(const ctx_t *c, int gx, int gy)
{
    box(c, gx, gy, WORD_T, WORD_H, PRISME_C_IVORY);
    box(c, gx, gy, 12, WORD_T, PRISME_C_IVORY);
    box(c, gx, gy + 18, 12, WORD_T, PRISME_C_IVORY);
    ring_sector_q4(c, Q4(gx + 11), Q4(gy + 12), Q4(12), Q4(6), BRAD(270), 32768u, PRISME_C_IVORY);
}

static void glyph_R(const ctx_t *c, int gx, int gy)
{
    int32_t leg[8];
    glyph_P(c, gx, gy);
    leg[0] = Q4(gx + 12); leg[1] = Q4(gy + 19);
    leg[2] = Q4(gx + 18); leg[3] = Q4(gy + 19);
    leg[4] = Q4(gx + 26); leg[5] = Q4(gy + 30);
    leg[6] = Q4(gx + 19); leg[7] = Q4(gy + 30);
    quad_q4(c, leg, PRISME_C_IVORY);
}

static void glyph_I(const ctx_t *c, int gx, int gy)
{
    box(c, gx, gy, WORD_T, WORD_H, PRISME_C_IVORY);
}

static void glyph_S(const ctx_t *c, int gx, int gy)
{
    int i;
    /* Dessine les points locaux (0..24, 0..30) translatés en (gx, gy). */
    for (i = 0; i < N_GLYPH_S - 1; i++)
        seg_round_q4(c, Q4(gx + GLYPH_S_PTS[i][0]), Q4(gy + GLYPH_S_PTS[i][1]),
                     Q4(gx + GLYPH_S_PTS[i + 1][0]), Q4(gy + GLYPH_S_PTS[i + 1][1]),
                     Q4(3), PRISME_C_IVORY);
}

static void glyph_M(const ctx_t *c, int gx, int gy)
{
    int32_t d1[8], d2[8];
    box(c, gx, gy, WORD_T, WORD_H, PRISME_C_IVORY);
    box(c, gx + 25, gy, WORD_T, WORD_H, PRISME_C_IVORY);
    d1[0] = Q4(gx + 3);  d1[1] = Q4(gy);
    d1[2] = Q4(gx + 9);  d1[3] = Q4(gy);
    d1[4] = Q4(gx + 19); d1[5] = Q4(gy + 30);
    d1[6] = Q4(gx + 12); d1[7] = Q4(gy + 30);
    quad_q4(c, d1, PRISME_C_IVORY);
    d2[0] = Q4(gx + 22); d2[1] = Q4(gy);
    d2[2] = Q4(gx + 28); d2[3] = Q4(gy);
    d2[4] = Q4(gx + 19); d2[5] = Q4(gy + 30);
    d2[6] = Q4(gx + 12); d2[7] = Q4(gy + 30);
    quad_q4(c, d2, PRISME_C_IVORY);
}

static void glyph_E(const ctx_t *c, int gx, int gy)
{
    box(c, gx, gy, WORD_T, WORD_H, PRISME_C_IVORY);
    box(c, gx, gy, 23, WORD_T, PRISME_C_IVORY);
    box(c, gx, gy + 12, 19, WORD_T, PRISME_C_IVORY);
    box(c, gx, gy + 24, 23, WORD_T, PRISME_C_IVORY);
}

static void draw_wordmark(const ctx_t *c)
{
    if (c->y1 <= WORD_Y || c->y0 >= WORD_Y + WORD_H)
        return;
    glyph_P(c, 33, WORD_Y);
    glyph_R(c, 65, WORD_Y);
    glyph_I(c, 99, WORD_Y);
    glyph_S(c, 113, WORD_Y);
    glyph_M(c, 145, WORD_Y);
    glyph_E(c, 184, WORD_Y);
}

/* ------------------------------------------------------------------ */
/* Couches animées (fonctions pures de ms)                              */
/* ------------------------------------------------------------------ */

static void draw_wave_in(const ctx_t *c, uint32_t ms)
{
    uint32_t p = progress_ms(ms, 0u, 120u, 1);
    polyline_q4(c, WAVE_IN, N_WAVE_IN, WAVE_HALF_W, p, PRISME_C_IVORY);
}

static void draw_thread(const ctx_t *c, uint32_t ms)
{
    uint32_t p = progress_ms(ms, 120u, 360u, 0);
    polyline_q4(c, THREAD, N_THREAD, THREAD_HALF_W, p, PRISME_C_IVORY);
}

static void draw_arcs(const ctx_t *c, uint32_t ms)
{
    uint32_t p, span;
    int i;
    if (ms <= 360u)
        return;
    p = progress_ms(ms, 360u, 520u, 1);
    span = ARC_SPAN_MIN + (((uint32_t)(ARC_SPAN - ARC_SPAN_MIN)) * p >> 16);
    for (i = 0; i < 4; i++) {
        int32_t ro = Q4(ARC_R[i]) + ARC_HALF_W;
        int32_t ri = Q4(ARC_R[i]) - ARC_HALF_W;
        /* Famille A (haut-droit) : fixe à 288°, extrémité libre horaire de 288° à 352° (sens horaire). */
        ring_sector_q4(c, Q4(CX0), Q4(CY0), ro, ri, ARC_A0, span, PRISME_C_IVORY);
        /* Famille B (bas-gauche) : fixe à 172°, extrémité libre anti-horaire de 172° à 108° (sens inverse). */
        ring_sector_q4(c, Q4(CX0), Q4(CY0), ro, ri,
                       (uint16_t)(ARC_B_END - span), span, PRISME_C_IVORY);
    }
}

static void draw_wave_out(const ctx_t *c, uint32_t ms)
{
    uint32_t p = progress_ms(ms, 360u, 520u, 1);
    polyline_q4(c, WAVE_OUT, N_WAVE_OUT, WAVE_HALF_W, p, PRISME_C_IVORY);
}

/* ------------------------------------------------------------------ */
/* API publique                                                        */
/* ------------------------------------------------------------------ */

int prisme_splash_band_height(int band)
{
    if (band < 0 || band >= PRISME_SPLASH_BANDS)
        return 0;
    return band == PRISME_SPLASH_BANDS - 1
               ? PRISME_SPLASH_H - (PRISME_SPLASH_BANDS - 1) * PRISME_SPLASH_BAND_H
               : PRISME_SPLASH_BAND_H;
}

static unsigned bands_for_rows(int y0, int y1)
{
    unsigned mask = 0;
    int b;
    for (b = 0; b < PRISME_SPLASH_BANDS; b++) {
        int by0 = b * PRISME_SPLASH_BAND_H;
        int by1 = by0 + prisme_splash_band_height(b) - 1;
        if (y1 >= by0 && y0 <= by1)
            mask |= 1u << b;
    }
    return mask;
}

unsigned prisme_splash_dirty_bands(uint32_t prev_ms, uint32_t now_ms)
{
    unsigned mask = 0;
    if (now_ms <= prev_ms)
        return PRISME_SPLASH_BANDS_ALL;
    if (prev_ms < 120u && now_ms > 0u)
        mask |= bands_for_rows(52, 94);     /* onde entrante : sommet y=59, bus y=86 */
    if (prev_ms < 360u && now_ms > 120u)
        mask |= bands_for_rows(24, 124);    /* prisme : y = 30 .. 118 + marge */
    if (prev_ms < 520u && now_ms > 360u) {
        mask |= bands_for_rows(14, 82);     /* arcs A (haut-droit) */
        mask |= bands_for_rows(88, 163);    /* arcs B (bas-gauche) */
        mask |= bands_for_rows(82, 122);    /* onde sortante */
    }
    return mask;
}

void prisme_splash_band(const prisme_splash_io *io, int band, uint32_t ms)
{
    ctx_t c_store;
    ctx_t *c = &c_store;
    int by0, bh;
    if (!io || !io->rect || band < 0 || band >= PRISME_SPLASH_BANDS)
        return;
    by0 = band * PRISME_SPLASH_BAND_H;
    bh = prisme_splash_band_height(band);
    if (ms > PRISME_SPLASH_DURATION_MS)
        ms = PRISME_SPLASH_DURATION_MS;

    c->io = io;
    c->x0 = 0;
    c->x1 = PRISME_SPLASH_W;
    c->y0 = by0;
    c->y1 = by0 + bh;

    box(c, 0, by0, PRISME_SPLASH_W, bh, PRISME_C_SLATE);
    draw_modules(c);
    draw_wordmark(c);
    draw_wave_in(c, ms);
    draw_thread(c, ms);
    draw_arcs(c, ms);
    draw_wave_out(c, ms);
    draw_nodes(c);
}
