/*
 * daw_bridge.c
 *
 * the norns side of the DAW plugin: a jack client ("daw") that receives the DAW's audio from
 * the plugin over UDP (127.0.0.1, see bridge_protocol.h), crosses from the DAW clock to the
 * jack clock with a fixed, known latency (bridge_core.c), and answers each block with norns'
 * output. the host's tempo and beat go on to matron's "host" clock source (clock_host.h).
 * while a plugin is rendering, crone's inputs come from the DAW instead of the audio interface
 * and crone's main output goes to the DAW instead of the speakers; when it stops (bye or 1 s of
 * silence) the original connections come back. the DAW's MIDI goes out of "daw:midi_out" into
 * norns' "virtual" device (matron-midi-N:virtual in), and what norns sends there
 * (matron-midi-N:virtual out, into "daw:midi_in") goes back to the plugin.
 *
 * started by linux/run.sh; idle until a plugin connects.
 */

#include "norns_instance.h"
#include <arpa/inet.h>
#include <netinet/in.h>
#include <pthread.h>
#include <sys/socket.h>
#include <errno.h>
#include <jack/jack.h>
#include <jack/midiport.h>
#include <jack/ringbuffer.h>
#include <jack/thread.h>
#include <semaphore.h>
#include <signal.h>
#include <stdbool.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#include "bridge_core.h"
#include "bridge_protocol.h"
#include "clock_host.h"

#define IDLE_TIMEOUT_MS 1000
#define MAX_LINKS 16
#define PORT_NAME 320 // jack_port_name_size() on jack2 is 256 + client name

static jack_client_t *client;
static jack_port_t *to_crone[NB_CHANNELS];   // our outputs -> crone-N:input_c
static jack_port_t *from_crone[NB_CHANNELS]; // crone:output_N -> our inputs
static _Atomic(bc_t *) adapter = NULL;
static atomic_bool reconfigure = false; // jack's period changed
static _Atomic uint32_t period_in_use = 0;

// MIDI with norns' "virtual" device, through JACK. rings between the UDP threads and the process
// callback: midi_tx to norns, midi_rx from norns ([u16 length][message] each)
#define MIDI_RING 16384
static jack_port_t *midi_to_norns, *midi_from_norns;
static jack_ringbuffer_t *midi_tx, *midi_rx;
static sem_t midi_rx_ready;
static atomic_bool midi_routing_changed = true;

static void midi_cycle(jack_nframes_t nframes) {
    void *out = jack_port_get_buffer(midi_to_norns, nframes);
    jack_midi_clear_buffer(out);
    uint16_t len;
    while (jack_ringbuffer_read_space(midi_tx) >= sizeof len) {
        jack_ringbuffer_peek(midi_tx, (char *)&len, sizeof len);
        if (jack_ringbuffer_read_space(midi_tx) < sizeof len + len) break;
        jack_ringbuffer_read_advance(midi_tx, sizeof len);
        jack_midi_data_t *to = jack_midi_event_reserve(out, 0, len);
        if (to) jack_ringbuffer_read(midi_tx, (char *)to, len);
        else jack_ringbuffer_read_advance(midi_tx, len);
    }
    void *in = jack_port_get_buffer(midi_from_norns, nframes);
    uint32_t n = jack_midi_get_event_count(in);
    int any = 0;
    for (uint32_t e = 0; e < n; e++) {
        jack_midi_event_t ev;
        if (jack_midi_event_get(&ev, in, e) != 0 || ev.size == 0 || ev.size > NB_MAX_MIDI) continue;
        len = (uint16_t)ev.size;
        if (jack_ringbuffer_write_space(midi_rx) < sizeof len + len) continue;
        jack_ringbuffer_write(midi_rx, (const char *)&len, sizeof len);
        jack_ringbuffer_write(midi_rx, (const char *)ev.buffer, len);
        any = 1;
    }
    if (any) sem_post(&midi_rx_ready);
}

#define CLIENT_NAME "daw"

// connections we replaced while active: src -> dst pairs
static char saved[MAX_LINKS][2][PORT_NAME];
static int n_saved = 0;

// this loop answers the DAW within one host buffer: schedule it like an audio thread
static void make_realtime(double period_s) {
    (void)period_s;
    // as jack's own process threads (RLIMIT_RTPRIO, or rtkit through PipeWire)
    int prio = jack_client_real_time_priority(client);
    if (jack_acquire_real_time_scheduling(pthread_self(), prio > 0 ? prio : 70) != 0) {
        fprintf(stderr, "daw_bridge: no real-time scheduling, the DAW may hear dropouts\n");
    }
}

static double now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000.0 + ts.tv_nsec / 1e6;
}

static int process(jack_nframes_t nframes, void *arg) {
    (void)arg;
    midi_cycle(nframes);
    float *to[NB_CHANNELS], *from[NB_CHANNELS];
    for (int c = 0; c < NB_CHANNELS; c++) {
        to[c] = (float *)jack_port_get_buffer(to_crone[c], nframes);
        from[c] = (float *)jack_port_get_buffer(from_crone[c], nframes);
    }
    bc_t *a = atomic_load(&adapter);
    if (a == NULL) {
        for (int c = 0; c < NB_CHANNELS; c++) {
            memset(to[c], 0, nframes * sizeof(float));
        }
        return 0;
    }
    // into the jack graph (to crone), out of it (from crone)
    bc_jack_cycle(a, jack_last_frame_time(client), to, (const float *const *)from, nframes);
    return 0;
}

static int on_buffer_size(jack_nframes_t nframes, void *arg) {
    (void)arg;
    // jack also calls this once at activation, with the period we already use
    if (nframes != atomic_load(&period_in_use)) {
        atomic_store(&reconfigure, true);
    }
    return 0;
}

static void on_shutdown(void *arg) {
    (void)arg;
    exit(0);
}

// The plugin can already be streaming when crone and its default routes appear
// (or reappear after SYSTEM > RESTART). Only notify from JACK callbacks.
static atomic_bool routing_changed = false;

static void on_port(jack_port_id_t port, int registered, void *arg) {
    (void)port;
    (void)registered;
    (void)arg;
    atomic_store(&routing_changed, true);
    atomic_store(&midi_routing_changed, true);
}

static int on_graph(void *arg) {
    (void)arg;
    atomic_store(&routing_changed, true);
    return 0;
}

static void save_and_disconnect(const char *src, const char *dst) {
    for (int i = 0; i < n_saved; i++) {
        if (!strcmp(saved[i][0], src) && !strcmp(saved[i][1], dst)) {
            jack_disconnect(client, src, dst);
            return;
        }
    }
    if (n_saved < MAX_LINKS && jack_disconnect(client, src, dst) == 0) {
        snprintf(saved[n_saved][0], PORT_NAME, "%s", src);
        snprintf(saved[n_saved][1], PORT_NAME, "%s", dst);
        n_saved++;
    }
}

// crone's main inputs and outputs: take them over from the audio interface
static void rewire_to_au(void) {
    char name[64];
    for (int c = 0; c < NB_CHANNELS; c++) {
        snprintf(name, sizeof(name), "crone-%d:input_%d", norns_instance(), c + 1);
        jack_port_t *in = jack_port_by_name(client, name);
        if (in != NULL) {
            const char **src = jack_port_get_all_connections(client, in);
            for (int i = 0; src != NULL && src[i] != NULL; i++) {
                if (strcmp(src[i], jack_port_name(to_crone[c])) != 0) {
                    save_and_disconnect(src[i], name);
                }
            }
            jack_free(src);
            if (!jack_port_connected_to(to_crone[c], name)) {
                jack_connect(client, jack_port_name(to_crone[c]), name);
            }
        }
        snprintf(name, sizeof(name), "crone-%d:output_%d", norns_instance(), c + 1);
        jack_port_t *out = jack_port_by_name(client, name);
        if (out != NULL) {
            const char **dst = jack_port_get_all_connections(client, out);
            for (int i = 0; dst != NULL && dst[i] != NULL; i++) {
                if (strncmp(dst[i], "system:", 7) == 0) {
                    save_and_disconnect(name, dst[i]);
                }
            }
            jack_free(dst);
            if (!jack_port_connected_to(from_crone[c], name)) {
                jack_connect(client, name, jack_port_name(from_crone[c]));
            }
        }
    }
}

static void rewire_back(void) {
    for (int c = 0; c < NB_CHANNELS; c++) {
        char name[64];
        snprintf(name, sizeof(name), "crone-%d:input_%d", norns_instance(), c + 1);
        jack_disconnect(client, jack_port_name(to_crone[c]), name);
        snprintf(name, sizeof(name), "crone-%d:output_%d", norns_instance(), c + 1);
        jack_disconnect(client, name, jack_port_name(from_crone[c]));
    }
    for (int i = 0; i < n_saved; i++) {
        jack_connect(client, saved[i][0], saved[i][1]);
    }
    n_saved = 0;
}

static void activate(uint32_t sample_rate, uint32_t daw_block, uint32_t margin) {
    // the bridge feeds crone and listens to it: a loop in jack's graph, one period late
    uint32_t period = jack_get_buffer_size(client);
    atomic_store(&period_in_use, period);
    bc_t *a = bc_create(sample_rate, jack_get_sample_rate(client), period, period, daw_block, margin);
    if (a == NULL) {
        fprintf(stderr, "daw_bridge: cannot create the bridge (%u Hz, period %u)\n", sample_rate,
                jack_get_buffer_size(client));
        return;
    }
    bool rewire = atomic_load(&adapter) == NULL;
    bc_t *old = atomic_exchange(&adapter, a);
    if (old != NULL) {
        // let a running process cycle finish with the old one
        usleep(20000);
        bc_destroy(old);
    }
    if (rewire) {
        rewire_to_au();
    }
    fprintf(stderr,
            "daw_bridge: plugin connected (%u Hz, host block %u, jack period %u, safety %u): latency %u frames "
            "(%.1f ms), norns audio goes through the DAW\n",
            sample_rate, daw_block, jack_get_buffer_size(client), margin, bc_latency(a),
            1000.0 * bc_latency(a) / sample_rate);
}

static void deactivate(const char *why) {
    bc_t *a = atomic_exchange(&adapter, NULL);
    if (a == NULL) {
        return;
    }
    rewire_back();
    // let a running process cycle finish with the old one
    usleep(100000);
    bc_destroy(a);
    fprintf(stderr, "daw_bridge: plugin gone (%s), norns audio back on the audio interface\n", why);
}

// the host clock for matron (clock_host.cc), at most every few ms
static int clock_sock = -1;
static struct sockaddr_in clock_addr;
static double clock_last_ms = 0;
static uint32_t clock_last_frame = 0;

static void clock_send(const bc_clock_t *c, uint32_t flags) {
    if (clock_sock < 0) {
        return;
    }
    clock_host_msg_t m = {CLOCK_HOST_MAGIC, 0, 0, 0, 0, 0};
    if (c != NULL) {
        m.jack_frame = c->jack_frame;
        m.beat = c->beat;
        m.tempo = c->tempo;
    }
    m.flags = flags;
    sendto(clock_sock, (const void *)&m, sizeof(m), 0, (struct sockaddr *)&clock_addr, sizeof(clock_addr));
}

static void clock_forward(bc_t *a) {
    bc_clock_t c;
    double t = now_ms();
    if (a == NULL || t - clock_last_ms < 4 || !bc_clock(a, &c) || c.jack_frame == clock_last_frame) {
        return;
    }
    clock_last_ms = t;
    clock_last_frame = c.jack_frame;
    uint32_t flags = CLOCK_HOST_CONNECTED;
    if (c.flags & NB_HOST_PLAYING) {
        flags |= CLOCK_HOST_PLAYING;
    }
    clock_send(&c, flags);
}

// the length of the MIDI message that starts with status (a sysex runs to its 0xf7)
static int midi_len(uint8_t status) {
    switch (status & 0xf0) {
    case 0x80: case 0x90: case 0xa0: case 0xb0: case 0xe0: return 3;
    case 0xc0: case 0xd0: return 2;
    }
    switch (status) {
    case 0xf1: case 0xf3: return 2;
    case 0xf2: return 3;
    default: return 1;
    }
}

// the DAW's MIDI (one packet, maybe several messages) towards norns, a JACK event each
static void midi_forward(const uint8_t *bytes, int n) {
    for (int at = 0; at < n;) {
        int len = 1;
        if (bytes[at] == 0xf0) {
            while (at + len < n && bytes[at + len - 1] != 0xf7) len++;
        } else if (bytes[at] & 0x80) {
            len = midi_len(bytes[at]);
            if (at + len > n) len = n - at;
        }
        uint16_t l = (uint16_t)len;
        if (jack_ringbuffer_write_space(midi_tx) >= sizeof l + l) {
            jack_ringbuffer_write(midi_tx, (const char *)&l, sizeof l);
            jack_ringbuffer_write(midi_tx, (const char *)bytes + at, l);
        }
        at += len;
    }
}

// our MIDI ports to norns' "virtual" device, again whenever the graph changes (norns restarted)
static void midi_connect(void) {
    char midi_in[48], midi_out[48];
    snprintf(midi_in, sizeof midi_in, "matron-midi-%d:virtual in", norns_instance());
    snprintf(midi_out, sizeof midi_out, "matron-midi-%d:virtual out", norns_instance());
    jack_connect(client, jack_port_name(midi_to_norns), midi_in);
    jack_connect(client, midi_out, jack_port_name(midi_from_norns));
}

// the other way: what norns sends to its virtual device goes to the plugin that is connected
static int plugin_sock = -1;
static _Atomic uint32_t plugin_port = 0; // network byte order, 0: nobody

static void *midi_return(void *arg) {
    (void)arg;
    uint8_t pkt[sizeof(nb_header_t) + NB_MAX_MIDI];
    for (;;) {
        sem_wait(&midi_rx_ready);
        uint16_t len;
        int n = 0;
        while (jack_ringbuffer_read_space(midi_rx) >= sizeof len) {
            jack_ringbuffer_peek(midi_rx, (char *)&len, sizeof len);
            if (n + len > NB_MAX_MIDI) break; // the rest in the next packet
            jack_ringbuffer_read_advance(midi_rx, sizeof len);
            jack_ringbuffer_read(midi_rx, (char *)pkt + sizeof(nb_header_t) + n, len);
            n += len;
        }
        if (jack_ringbuffer_read_space(midi_rx) >= sizeof len) sem_post(&midi_rx_ready);
        uint32_t port = atomic_load(&plugin_port);
        if (n == 0 || port == 0) {
            continue;
        }
        nb_header_t h = {0};
        h.magic = NB_MAGIC;
        h.type = NB_MIDI;
        h.frames = (uint16_t)n;
        memcpy(pkt, &h, sizeof(h));
        struct sockaddr_in to = {0};
        to.sin_family = AF_INET;
        to.sin_port = (uint16_t)port;
        to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        sendto(plugin_sock, (const char *)pkt, (int)sizeof(h) + n, 0, (struct sockaddr *)&to, sizeof(to));
    }
    return NULL;
}

static void midi_open(void) {
    midi_tx = jack_ringbuffer_create(MIDI_RING);
    midi_rx = jack_ringbuffer_create(MIDI_RING);
    jack_ringbuffer_mlock(midi_tx);
    jack_ringbuffer_mlock(midi_rx);
    sem_init(&midi_rx_ready, 0, 0);
}

int main(void) {
    signal(SIGPIPE, SIG_IGN);
    jack_status_t status;
    client = jack_client_open(CLIENT_NAME, JackNoStartServer, &status);
    if (client == NULL) {
        fprintf(stderr, "daw_bridge: no jack server\n");
        return 1;
    }
    for (int c = 0; c < NB_CHANNELS; c++) {
        char name[16];
        snprintf(name, sizeof(name), "out_%d", c + 1);
        to_crone[c] = jack_port_register(client, name, JACK_DEFAULT_AUDIO_TYPE, JackPortIsOutput, 0);
        snprintf(name, sizeof(name), "in_%d", c + 1);
        from_crone[c] = jack_port_register(client, name, JACK_DEFAULT_AUDIO_TYPE, JackPortIsInput, 0);
    }
    midi_open();
    midi_to_norns = jack_port_register(client, "midi_out", JACK_DEFAULT_MIDI_TYPE, JackPortIsOutput, 0);
    midi_from_norns = jack_port_register(client, "midi_in", JACK_DEFAULT_MIDI_TYPE, JackPortIsInput, 0);
    jack_set_process_callback(client, process, NULL);
    jack_set_buffer_size_callback(client, on_buffer_size, NULL);
    jack_set_port_registration_callback(client, on_port, NULL);
    jack_set_graph_order_callback(client, on_graph, NULL);
    jack_on_shutdown(client, on_shutdown, NULL);
    if (jack_activate(client) != 0) {
        fprintf(stderr, "daw_bridge: cannot activate\n");
        return 1;
    }
    atomic_store(&period_in_use, jack_get_buffer_size(client));
    atomic_store(&reconfigure, false);


    int port = getenv("NORNS_AUV3_PORT") ? atoi(getenv("NORNS_AUV3_PORT")) : NB_PORT;
    int sock = socket(AF_INET, SOCK_DGRAM, 0);
    struct sockaddr_in addr = {0};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (sock < 0 || bind(sock, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        fprintf(stderr, "daw_bridge: cannot bind 127.0.0.1:%d (%s)\n", port, strerror(errno));
        return 1;
    }
    struct timeval tv = {0, 200000};
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    fprintf(stderr, "daw_bridge: waiting for the plugin on 127.0.0.1:%d\n", port);
    plugin_sock = sock;
    pthread_t midi_thread;
    pthread_create(&midi_thread, NULL, midi_return, NULL);
    pthread_detach(midi_thread);
    make_realtime(jack_get_buffer_size(client) / (double)jack_get_sample_rate(client));

    clock_sock = socket(AF_INET, SOCK_DGRAM, 0);
    clock_addr.sin_family = AF_INET;
    clock_addr.sin_port =
        htons(getenv("NORNS_HOST_CLOCK_PORT") ? atoi(getenv("NORNS_HOST_CLOCK_PORT")) : CLOCK_HOST_PORT);
    clock_addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

    uint8_t pkt[NB_MAX_PACKET];
    float in[NB_CHANNELS][NB_BLOCK], out[NB_CHANNELS][NB_BLOCK];
    float *inp[NB_CHANNELS], *outp[NB_CHANNELS];
    for (int c = 0; c < NB_CHANNELS; c++) {
        inp[c] = in[c];
        outp[c] = out[c];
    }
    uint32_t rate = 0, daw_block = 0, margin = 0, next_seq = 0;
    bool debug = getenv("NORNS_AUV3_DEBUG") != NULL;
    double debug_ms = 0;
    double last = 0;

    for (;;) {
        if (atomic_exchange(&midi_routing_changed, false)) {
            midi_connect();
        }
        struct sockaddr_in from;
        socklen_t flen = sizeof(from);
        ssize_t n = recvfrom(sock, (void *)pkt, sizeof(pkt), 0, (struct sockaddr *)&from, &flen);
        if (n < (ssize_t)sizeof(nb_header_t)) {
            if (atomic_load(&adapter) != NULL && now_ms() - last > IDLE_TIMEOUT_MS) {
                deactivate("silent for 1 s");
                clock_send(NULL, 0);
                rate = 0;
            }
            continue;
        }
        nb_header_t h;
        memcpy(&h, pkt, sizeof(h));
        if (h.magic != NB_MAGIC) {
            continue;
        }
        last = now_ms();
        if (h.type == NB_MIDI) {
            if (h.frames <= NB_MAX_MIDI && n >= (ssize_t)(sizeof(h) + h.frames)) {
                midi_forward(pkt + sizeof(h), h.frames);
            }
            continue;
        }
        if (h.type == NB_BYE) {
            atomic_store(&plugin_port, 0);
            deactivate("it said bye");
            clock_send(NULL, 0);
            rate = 0;
            continue;
        }
        if (h.type != NB_AUDIO || h.frames != NB_BLOCK || n != (ssize_t)(sizeof(h) + NB_AUDIO_BYTES(NB_BLOCK))) {
            continue;
        }
        atomic_store(&plugin_port, from.sin_port);
        // a new configuration: sample rate, a bigger host block, the safety setting, jack's period.
        // the host block only grows, so a host that varies its calls settles after one change.
        uint32_t want_block = h.daw_block > daw_block ? h.daw_block : daw_block;
        // the plugin started over (new render resources): its block numbers begin again at 0
        bool restarted = rate != 0 && (int32_t)(h.seq - next_seq) < -64;
        next_seq = h.seq + 1;
        if (h.sample_rate != rate || want_block != daw_block || h.margin != margin || restarted ||
            atomic_exchange(&reconfigure, false)) {
            if (h.sample_rate != rate || restarted) {
                deactivate("it started over");
                want_block = h.daw_block;
            }
            rate = h.sample_rate;
            daw_block = want_block;
            margin = h.margin;
            activate(rate, daw_block, margin);
        }
        bc_t *a = atomic_load(&adapter);
        if (a != NULL && atomic_exchange(&routing_changed, false)) {
            rewire_to_au();
        }
        for (int c = 0; c < NB_CHANNELS; c++) {
            memcpy(in[c], pkt + sizeof(h) + c * NB_BLOCK * sizeof(float), NB_BLOCK * sizeof(float));
        }
        if (a != NULL) {
            bc_host_t host = {h.flags, h.tempo, h.beat};
            bc_daw_block(a, (int64_t)h.seq * NB_BLOCK, jack_frame_time(client), (const float *const *)inp, outp,
                         &host);
            h.latency = bc_latency(a);
            h.underruns = bc_underruns(a);
            h.flags = bc_settled(a) ? NB_SETTLED : 0;
        } else {
            memset(out, 0, sizeof(out));
            h.latency = 0;
            h.underruns = 0;
            h.flags = 0;
        }
        memcpy(pkt, &h, sizeof(h));
        for (int c = 0; c < NB_CHANNELS; c++) {
            memcpy(pkt + sizeof(h) + c * NB_BLOCK * sizeof(float), out[c], NB_BLOCK * sizeof(float));
        }
        sendto(sock, (const void *)pkt, sizeof(h) + NB_AUDIO_BYTES(NB_BLOCK), 0, (struct sockaddr *)&from, flen);
        clock_forward(a);
        if (debug && a != NULL && now_ms() - debug_ms > 1000) {
            debug_ms = now_ms();
            uint32_t cap, ans;
            bc_underruns_split(a, &cap, &ans);
            fprintf(stderr, "daw_bridge: fill %.1f (target %.1f), clock ratio %.6f, dropouts %u in / %u out\n",
                    bc_fill(a), bc_target_fill(a), bc_step(a) * jack_get_sample_rate(client) / rate, cap, ans);
        }
    }
}
