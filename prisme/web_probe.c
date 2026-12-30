/* Browser-only test hooks for the optional Web MIDI path.
 * Compiled separately for the web emulator (fm1.toml web = ["web_probe.c"])
 * so the visibility attributes are not blanked by plat_host.c. Read-only:
 * they expose the same smoothed controller and bend probes as the host. */
#include "engine.h"

__attribute__((used, visibility("default"))) int app_probe_x(int i)
{
    return engine_probe_x(i);
}
__attribute__((used, visibility("default"))) int app_probe_bend(void)
{
    return engine_probe_bend();
}

#ifdef PLAT_WEB
/* Read-only v3 bank RAM introspection for tests/wasm.mjs (web build only, never target). */
extern void *app_bank3_ram_ptr(void);
extern uint32_t app_bank3_ram_size(void);
extern int app_bank3_load_kind(void);
__attribute__((used, visibility("default"))) uint32_t app_probe_bank3_ptr(void)
{
    return (uint32_t)(uintptr_t)app_bank3_ram_ptr();
}
__attribute__((used, visibility("default"))) uint32_t app_probe_bank3_size(void)
{
    return app_bank3_ram_size();
}
__attribute__((used, visibility("default"))) int app_probe_bank3_kind(void)
{
    return app_bank3_load_kind();
}
extern int app_test_slot_ui(void);
extern int app_test_source_ui(void);
__attribute__((used, visibility("default"))) int app_probe_slot(void)
{
    return app_test_slot_ui();
}
__attribute__((used, visibility("default"))) int app_probe_source(void)
{
    return app_test_source_ui();
}
extern int app_test_voices_ui(void);
__attribute__((used, visibility("default"))) int app_probe_voices(void)
{
    return app_test_voices_ui();
}
/* Read-only device-clock probes: the 48 kHz context must still advance Chorus A
 * at the engine's fixed 44.1 kHz rate through the standard resampler. */
extern int engine_probe_chorus_phase(void);
extern int engine_probe_chorus_write(void);
__attribute__((used, visibility("default"))) int app_probe_chorus_phase(void)
{
    return engine_probe_chorus_phase();
}
__attribute__((used, visibility("default"))) int app_probe_chorus_write(void)
{
    return engine_probe_chorus_write();
}
#endif
