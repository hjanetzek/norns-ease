#pragma once

#include <stdbool.h>
#include <sys/types.h>

#include "device_common.h"

#ifdef __cplusplus
extern "C" {
#endif

struct midi_jack_slot; // its JACK ports (platform/linux/device_midi_jack.inc)

struct dev_midi {
    struct dev_common dev;
    bool clock_enabled;
    struct midi_jack_slot *slot;
};

extern unsigned int dev_midi_port_count(const char *path);

extern int dev_midi_init(void *self, unsigned int port_index, bool multiport_device);
extern int dev_midi_virtual_init(void *self);

extern void dev_midi_deinit(void *self);
extern void *dev_midi_start(void *self);
extern ssize_t dev_midi_send(void *self, uint8_t *data, size_t n);

// MIDI devices come and go with the physical MIDI ports in the JACK graph
extern void midi_jack_watch_start(void);
// "grid in": raw keys of the virtual grid from zynthian (device_midi_jack.inc)
extern void midi_jack_grid_in_start(void);
extern void midi_jack_watch_stop(void);
// the names of the devices that can play into norns, one per line (as snprintf: the length all
// of them need)
extern size_t midi_jack_input_names(char *out, size_t size);
// messages for one of Noodles' own devices (path "noodles:..."), from any thread
extern void midi_jack_inject(const char *path, const uint8_t *data, size_t n);

#ifdef __cplusplus
}
#endif
