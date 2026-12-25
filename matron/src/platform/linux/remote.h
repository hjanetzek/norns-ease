// Noodles as others see it: the shared memory of plugin/noodles_shm.h (the plugin's window, the
// VCV module), and the controls they send back by UDP (plugin/remote_protocol.h)
#pragma once

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

// makes this instance's file (NOODLES_INSTANCE) and keeps its heartbeat. 0: done, or done before.
// -1: none (another Noodles of this instance runs, or no directory for it)
int remote_open(void);
// on the way out: readers see Noodles gone, the file goes
void remote_close(void);
// remote_open, and control(kind, n, value) for the controls sent to remote_port(), called from a
// thread of its own. control NULL: no controls
void remote_init(void (*control)(int kind, int n, int value));
int remote_port(void);

// what the window shows besides the screen
void remote_state(const void *state, int size, int style);
// a new 128x64 picture, rows of `stride` bytes, 0xXXrrggbb (cairo RGB24 / ARGB32)
void remote_frame(const unsigned char *data, int stride);
// the virtual grid's lights (16 x 16 bytes, row by row); cols 0: no grid
void remote_grid(int cols, int rows, const unsigned char *level, int intensity);
// the virtual arc's rings (4 x 64 bytes); NULL: no arc
void remote_arc(const unsigned char *level, int intensity, const double *turns);
// a knob (0-15), X (16) or Y (17) moved by a mod's controller, 0-16383
void remote_follow(int i, int value);
// the script's parameters for the knobs, as lua/core/menu.lua writes noodles_params.txt
void remote_params(const char *text, size_t length);
// the script's parameters (noodles_shm.h, PRMV): the layout, count records; one record's value
void remote_prmv_layout(const char *text, size_t length, int count);
void remote_prmv_value(int record, double value, const char *text);
// norns has started (NSHM_READY) or failed to (NSHM_FAILED)
void remote_ready(int ready);
// the script: NSHM_SCRIPT_*, its path as norns names it and in the norns home
void remote_script(int state, const char *path, const char *real_path);
// the screen's display list of this frame (linux/display-list.md)
void remote_dlist(const void *data, size_t length);
// the virtual crow: plugged, the inputs' and outputs' volts, the inputs' modes, the scope
void remote_crow(int plugged, const double in[2], const double out[4], const char mode[2][32],
                 const float scope_min[6][160], const float scope_max[6][160]);

#ifdef __cplusplus
}
#endif
