#pragma once
// norns' ease-mpe surface client (headless_devices.cc): what matron's other parts tell it
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

// screen.update(): the frame's display list, on matron's thread (the display's one writer)
void headless_surface_display(const void *data, size_t length);
// norns' startup is over (1, or 2 after its timeout: the menu takes keys either way): K1-K3 and
// E1-E3 from the surface are ignored until then, and the surface's client_state stays STARTING
void headless_surface_ready(int ready);
// grid_in (device_midi_jack.inc): a key of the virtual grid from zynthian's DBM pad mode (x, y
// 0-based), counted apart from the surface's; release: all of grid_in's keys up
void headless_grid_in(int x, int y, int down);
void headless_grid_in_release(void);

#ifdef __cplusplus
}
#endif
