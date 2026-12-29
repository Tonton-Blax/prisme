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
