#include <math.h>
#include <pthread.h>
#include <string.h>
#include <unistd.h>

#include "clock.h"
#include "clock_host.h"
#include "jack_client.h"

// a jump of the host's beat (a locate, a loop) bigger than this reschedules the syncs
#define JUMP_BEATS 0.01
// how far back a host start still catches a sync boundary
#define START_GRACE_S 0.05

static clock_reference_t clock_host_reference;
static pthread_t clock_host_thread;
static pthread_mutex_t clock_host_lock;
static int clock_host_state = 0; // CLOCK_HOST_* of the last message
static double clock_host_tempo = 120;

void clock_host_init(void) {
    pthread_mutex_init(&clock_host_lock, NULL);
    clock_reference_init(&clock_host_reference);
    clock_update_source_reference(&clock_host_reference, 0, 60.0 / clock_host_tempo);
}

static void set_reference(double beat, double tempo) {
    clock_update_source_reference(&clock_host_reference, beat, 60.0 / tempo);
}

void clock_host_handle(const clock_host_msg_t *m, uint32_t now_frame) {
    pthread_mutex_lock(&clock_host_lock);
    int was = clock_host_state;
    int now_state = (m->flags & CLOCK_HOST_CONNECTED) ? (int)m->flags : 0;
    bool tempo_ok = isfinite(m->tempo) && m->tempo >= 1 && m->tempo <= 999 && isfinite(m->beat);
    if (tempo_ok) {
        clock_host_tempo = m->tempo;
    }
    double current = clock_get_reference_beat(&clock_host_reference);

    if ((now_state & CLOCK_HOST_PLAYING) && tempo_ok) {
        // the message's beat, carried forward to now
        double late_s = (double)(int32_t)(now_frame - m->jack_frame) / jack_sample_rate;
        double beat = m->beat + late_s * m->tempo / 60.0;
        set_reference(beat, m->tempo);
        if (!(was & CLOCK_HOST_PLAYING)) {
            // the host started: line the syncs up with its position (a sync on the start
            // beat itself still fires, this message comes a few ms after it), tell the script
            clock_reschedule_sync_events_from_source_at(CLOCK_SOURCE_HOST,
                                                        beat - START_GRACE_S * m->tempo / 60.0);
            clock_post_start_from_source(CLOCK_SOURCE_HOST);
        } else if (fabs(beat - current) > JUMP_BEATS) {
            clock_reschedule_sync_events_from_source_at(CLOCK_SOURCE_HOST, beat);
        }
    } else {
        // stopped or gone: keep running from where we are, at the host's tempo
        set_reference(current, clock_host_tempo);
        if (was & CLOCK_HOST_PLAYING) {
            clock_stop_from_source(CLOCK_SOURCE_HOST);
        }
    }
    clock_host_state = now_state;
    pthread_mutex_unlock(&clock_host_lock);
}

// reads JACK transport every CLOCK_HOST_POLL_MS (jack_transport_query is fine off the audio
// thread). a reading without a timebase master is applied once, as "gone"
static void *clock_host_run(void *p) {
    (void)p;
    for (;;) {
        clock_host_msg_t m;
        memset(&m, 0, sizeof(m));
        int rolling = 0;
        if (jack_client_get_transport(&m.beat, &m.tempo, &m.jack_frame, &rolling)) {
            // starting (a start, a locate): nothing to take yet, the clock runs on as it was
            if (rolling == 2) {
                usleep(CLOCK_HOST_POLL_MS * 1000);
                continue;
            }
            m.flags = CLOCK_HOST_CONNECTED | (rolling ? CLOCK_HOST_PLAYING : 0u);
        }
        if (m.flags != 0 || clock_host_get_state() != 0) {
            clock_host_handle(&m, jack_client_get_frame_time());
        }
        usleep(CLOCK_HOST_POLL_MS * 1000);
    }
    return NULL;
}

void clock_host_start(void) {
    pthread_create(&clock_host_thread, NULL, &clock_host_run, NULL);
    pthread_setname_np(clock_host_thread, "clock_host");
}

double clock_host_get_beat(void) {
    return clock_get_reference_beat(&clock_host_reference);
}

double clock_host_get_tempo(void) {
    return clock_get_reference_tempo(&clock_host_reference);
}

int clock_host_get_state(void) {
    pthread_mutex_lock(&clock_host_lock);
    int s = clock_host_state;
    pthread_mutex_unlock(&clock_host_lock);
    return s;
}
