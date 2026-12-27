#pragma once

// the "host" clock source: JACK transport, as its timebase master gives it (zynthian's
// sequencer): its tempo, its position as beats from bar 1 beat 1, and whether it rolls. a thread
// reads it every CLOCK_HOST_POLL_MS; the transport starting runs the script's
// clock.transport.start, stopping .stop, a locate or a loop lines clock.sync up with the new
// position. while it is stopped, or without a timebase master, norns' clock runs on at the
// last tempo.

#include <stdint.h>

#define CLOCK_HOST_POLL_MS 5

#define CLOCK_HOST_CONNECTED 1u // a timebase master gives bar|beat|tick
#define CLOCK_HOST_PLAYING 2u   // the transport rolls

typedef struct {
    uint32_t jack_frame; // jack_frame_time the beat belongs to
    double beat;
    double tempo;   // bpm
    uint32_t flags; // CLOCK_HOST_*
} clock_host_msg_t;

#ifdef __cplusplus
extern "C" {
#endif

void clock_host_init(void);
void clock_host_start(void);
double clock_host_get_beat(void);
double clock_host_get_tempo(void);
// for the lua side: CLOCK_HOST_* (1: a timebase master, 3: and the transport rolls)
int clock_host_get_state(void);
// apply one reading (the polling thread calls this; tests call it directly)
void clock_host_handle(const clock_host_msg_t *m, uint32_t now_frame);

#ifdef __cplusplus
}
#endif
