/*
 * PRISME — splash « Signal » (lot 8A : dessin procédural autonome).
 *
 * C99 portable, entier uniquement (pas de libm, pas de flottant), sans tas,
 * sans état mutable global et sans framebuffer plein écran.
 *
 * Le dessin est découpé en 4 bandes horizontales compatibles avec le tampon
 * existant 240 x 64 de gfx.c (APP_CANVAS_PX = 240*64 dans prisme/app.h) :
 *   bande 0 : y =   0 ..  63 (64 lignes)
 *   bande 1 : y =  64 .. 127 (64 lignes)
 *   bande 2 : y = 128 .. 191 (64 lignes)
 *   bande 3 : y = 192 .. 239 (48 lignes)
 *
 * Chaque appel à prisme_splash_band() redessine intégralement la bande demandée
 * (fond ardoise compris) pour l'instant ms (temps écoulé en millisecondes,
 * borné à [0, PRISME_SPLASH_DURATION_MS]). Les rectangles émis par le moteur
 * sont exprimés en coordonnées écran (x dans [0,240), y dans la bande) et ne
 * sortent jamais de la bande ni de l'écran 240 x 240.
 */
#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PRISME_SPLASH_W 240
#define PRISME_SPLASH_H 240
#define PRISME_SPLASH_BAND_H 64
#define PRISME_SPLASH_BANDS 4
#define PRISME_SPLASH_BANDS_ALL 0x0Fu
#define PRISME_SPLASH_DURATION_MS 650u

/* Cinq aplats RGB565 (non permutés : ordre R5G6B5 standard, cf. macro RGB de gfx.c). */
#define PRISME_SPLASH_RGB(r, g, b) \
    ((uint16_t)(((((uint16_t)(r)) & 0xF8u) << 8) | ((((uint16_t)(g)) & 0xFCu) << 3) | (((uint16_t)(b)) >> 3)))

#define PRISME_C_SLATE PRISME_SPLASH_RGB(0x20, 0x2D, 0x36) /* #202D36 ardoise */
#define PRISME_C_INK   PRISME_SPLASH_RGB(0x10, 0x1B, 0x24) /* #101B24 encre   */
#define PRISME_C_IVORY PRISME_SPLASH_RGB(0xF6, 0xE8, 0xC8) /* #F6E8C8 ivoire  */
#define PRISME_C_OCHRE PRISME_SPLASH_RGB(0xE5, 0xA2, 0x43) /* #E5A243 ocre    */
#define PRISME_C_BRICK PRISME_SPLASH_RGB(0xBE, 0x50, 0x33) /* #BE5033 brique  */

typedef struct {
    /* Dessine un rectangle plein de w*h pixels en (x, y) coordonnées écran. */
    void (*rect)(void *ctx, int x, int y, int w, int h, uint16_t color);
    void *ctx;
} prisme_splash_io;

/* Hauteur de la bande b (0..3) : 64, sauf bande 3 = 48. */
int prisme_splash_band_height(int band);

/*
 * Masque des bandes susceptibles d'avoir changé entre prev_ms et now_ms
 * (now_ms > prev_ms : temps écoulé, jamais nombre d'images).
 * Toujours sous-ensemble de PRISME_SPLASH_BANDS_ALL. Retourne 0 pendant la tenue
 * finale et après PRISME_SPLASH_DURATION_MS : aucun redessin pendant la tenue.
 * Si now_ms <= prev_ms (saut d'horloge), retourne PRISME_SPLASH_BANDS_ALL.
 */
unsigned prisme_splash_dirty_bands(uint32_t prev_ms, uint32_t now_ms);

/* Redessine la bande band (0..3) à l'instant ms (0..650 ms ; valeur bornée). */
void prisme_splash_band(const prisme_splash_io *io, int band, uint32_t ms);

#ifdef __cplusplus
}
#endif
