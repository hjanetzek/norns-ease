#include "../../plugin/norns_instance.h"
#include <atomic>
#include <pthread.h>
#include <stdio.h>

#include <jack/jack.h>

#include "jack_client.h"

static jack_client_t *jack_client;
double jack_sample_rate;

std::atomic<uint32_t> xrun_count{0};

// maintain a 64-bit frame counter from jack's 32-bit frame time.
// extends wraparound at 48khz from ~25 hours to millions of years.
static uint64_t g_last_total_frames = 0ULL;

// protects access to g_last_total_frames.
// a mutex is safe here as time is not read from the audio thread.
static pthread_mutex_t g_time_lock = PTHREAD_MUTEX_INITIALIZER;

static int xrun_callback(void *) {
    std::atomic_fetch_add(&xrun_count, 1);
    return 0;
}

int jack_client_init() {
    char name[32];
    jack_client = jack_client_open(norns_instance_name("matron-clock", name, sizeof name), JackNoStartServer, NULL);
    if (jack_client == NULL) {
        fprintf(stderr, "failed to create JACK client\n");
        goto fail;
    }

    jack_set_xrun_callback(jack_client, &xrun_callback, 0);

    if (jack_activate(jack_client)) {
        fprintf(stderr, "failed to activate JACK client");
        goto fail;
    }

    jack_sample_rate = (float)jack_get_sample_rate(jack_client);
    return 0;
fail:
    return 1;
}

void jack_client_deinit() {
    jack_client_close(jack_client);
}

float jack_client_get_cpu_load() {
    return jack_cpu_load(jack_client);
}

uint32_t jack_client_get_xrun_count() {
    uint32_t count = std::atomic_exchange(&xrun_count, 0);
    return count;
}

uint32_t jack_client_get_frame_time() {
    return (uint32_t)jack_frame_time(jack_client);
}

int jack_client_get_transport(double *beat, double *tempo, uint32_t *frame, int *rolling) {
    if (jack_client == NULL) {
        return 0;
    }
    jack_position_t pos;
    jack_transport_state_t state = jack_transport_query(jack_client, &pos);
    if (!(pos.valid & JackPositionBBT) || pos.beats_per_bar <= 0 || pos.ticks_per_beat <= 0 ||
        pos.bar < 1 || pos.beat < 1) {
        return 0;
    }
    // the bars before this one at its meter (a meter change moves the count: rare, and only
    // what clock.sync lines up with)
    *beat = (pos.bar - 1) * (double)pos.beats_per_bar + (pos.beat - 1) + pos.tick / pos.ticks_per_beat;
    *tempo = pos.beats_per_minute;
    *frame = (uint32_t)jack_time_to_frames(jack_client, pos.usecs);
    // Starting: JACK passes through it on a start and on every locate or reposition while
    // rolling (a loop): that is no stop, the beat just moves
    *rolling = state == JackTransportRolling || state == JackTransportStarting;
    return 1;
}

// the jack frame time last seen (32 bits), and the frames counted since the start (64 bits)
static uint32_t g_last_frames_32 = 0;

double jack_client_get_current_time() {
    uint32_t current_frames = (uint32_t)jack_frame_time(jack_client);

    pthread_mutex_lock(&g_time_lock);

    // calculate delta using modulo arithmetic properties
    int32_t delta = (int32_t)(current_frames - g_last_frames_32);

    if (delta >= 0) {
        g_last_total_frames += (uint64_t)delta;
        g_last_frames_32 = current_frames;
    } else if (delta < -(int32_t)(jack_sample_rate / 10)) {
        // the frame time went back (PipeWire's JACK restarts it when its driver or device
        // changes): count on from here. waiting for it to pass the old value froze norns'
        // clock (every clock.sleep / clock.sync) for as long as it had run before
        fprintf(stderr, "jack: frame time went back %d frames, the clock counts on from there\n", -delta);
        g_last_frames_32 = current_frames;
    }
    // (a few frames back: jitter, ignored until the frame time is past the last value again)

    uint64_t result = g_last_total_frames;

    pthread_mutex_unlock(&g_time_lock);

    return (double)result / jack_sample_rate;
}

const char **jack_client_get_input_ports() {
    return jack_get_ports(jack_client, NULL, NULL, JackPortIsInput);
}

const char **jack_client_get_output_ports() {
    return jack_get_ports(jack_client, NULL, NULL, JackPortIsOutput);
}

uint32_t jack_client_get_buffer_size() {
    return jack_client ? jack_get_buffer_size(jack_client) : 0;
}

// the interface's audio ports in JACK's order: capture (inputs) or playback (outputs). jackd
// names them system:capture_N, PipeWire after the device ("Scarlett 18i20 ...:capture_AUX0")
const char **jack_client_get_physical_ports(bool capture) {
    return jack_get_ports(jack_client, NULL, JACK_DEFAULT_AUDIO_TYPE,
                          JackPortIsPhysical | (capture ? JackPortIsOutput : JackPortIsInput));
}

const char **jack_client_get_port_connections(const char *port_name) {
    const jack_port_t *port = jack_port_by_name(jack_client, port_name);
    if (port != NULL) {
        return jack_port_get_all_connections(jack_client, port);
    }
    return NULL;
}

bool jack_client_connect(const char *source_name, const char *destination_name) {
    return jack_connect(jack_client, source_name, destination_name) == 0;
}

bool jack_client_disconnect(const char *source_name, const char *destination_name) {
    return jack_disconnect(jack_client, source_name, destination_name) == 0;
}

void jack_client_free_port_list(const char **list) {
    jack_free(list);
}

#ifdef NORNS_TEST
void jack_client_test_set_time_state(uint64_t frames) {
    pthread_mutex_lock(&g_time_lock);
    g_last_total_frames = frames;
    g_last_frames_32 = (uint32_t)frames;
    pthread_mutex_unlock(&g_time_lock);
}

void jack_client_test_reset_time_state(void) {
    jack_client_test_set_time_state(0ULL);
}
#endif // NORNS_TEST