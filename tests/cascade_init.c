/* Lot 13.3 correction 1: the isolated stress hook must not clear FX twice.
 * Build with PRISME_BENCH_CASCADE=1 (see Makefile target cascade-init). */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "engine.c"

#if !PRISME_BENCH_CASCADE
#error "cascade_init requires PRISME_BENCH_CASCADE=1"
#endif

int main(void)
{
    PatchV3 p;
    factory_v3(&p, 2);
    memset(&chorus, 0xA5, sizeof chorus);
    memset(&plate, 0xA5, sizeof plate);
    engine_init_v3(&p);
    FxChorusDouble c;
    FxReverbPlateHalf pl;
    fx_chorus_double_init(&c, .30f, .55f, .85f, .35f);
    fx_reverb_plate_half_init(&pl, .55f, .65f, .65f, .30f);
    assert(memcmp(&chorus, &c, sizeof c) == 0);
    assert(memcmp(&plate, &pl, sizeof pl) == 0);
    puts("cascade init: one clear produces the exact reference FX state");
    return 0;
}
