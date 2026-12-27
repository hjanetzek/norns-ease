#pragma once
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// exposed for the clock module?
extern double jack_sample_rate;

// initialize jack client
// returns 0 on success
extern int jack_client_init();

extern void jack_client_deinit();

// return the running estimate of audio CPU load reported by jack
// returns ratio in [0,1]
extern float jack_client_get_cpu_load();

// update and return estimate of underrun count since last query
extern uint32_t jack_client_get_xrun_count();

// get system time in seconds derived from JACK frames.
// tracks wraparound to maintain a monotonic 64-bit frame counter.
extern double jack_client_get_current_time();

// jack's current frame time (jack_frame_time), 32 bits, wraps
extern uint32_t jack_client_get_frame_time();

// JACK transport, when a timebase master gives bar|beat|tick (zynthian's sequencer): the
// position as beats from 1|1, the tempo (bpm), the frame time that position belongs to and
// whether the transport rolls. returns 0 without one (no BBT)
extern int jack_client_get_transport(double *beat, double *tempo, uint32_t *frame, int *rolling);

extern const char **jack_client_get_input_ports();
extern const char **jack_client_get_output_ports();
extern const char **jack_client_get_port_connections(const char *port_name);
extern const char **jack_client_get_physical_ports(bool capture);
extern uint32_t jack_client_get_buffer_size();
extern void jack_client_free_port_list(const char **list);
extern bool jack_client_connect(const char *source_name, const char *destination_name);
extern bool jack_client_disconnect(const char *source_name, const char *destination_name);

#ifdef __cplusplus
}
#endif
