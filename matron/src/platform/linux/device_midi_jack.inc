// -*- c++ -*-
/*
 * device_midi_jack.inc: norns' MIDI devices as JACK MIDI ports (included by device/device_midi.cc,
 * after its parser).
 *
 * one JACK client, "matron-midi". every physical MIDI port pair in the JACK graph (PipeWire shows
 * each ALSA MIDI port as one, "Midi-Bridge:Scarlett 18i20 USB: MIDI 1 (capture)") is a norns MIDI
 * device: matron registers an input and an output port for it and connects them. "virtual" is a
 * pair connected to nothing: other programs connect to it.
 *
 * the process callback only copies: incoming events go into a ring per device and wake the
 * device's thread (dev_midi_start), which parses them as norns always has; dev_midi_send puts
 * messages into another ring that the next cycle writes out. ports come and go with JACK's
 * port callbacks (midi_jack_watch), which replaces udev's sound devices.
 *
 * devices whose path starts with MIDI_INTERNAL_PATH (the KEYS window's) have no JACK ports:
 * midi_jack_inject() puts their messages straight into the device's ring.
 *
 * "record" (the engine build) is a device with only an output: a script's translation of what is
 * played goes there, and zynthian records it. "grid in" is an input that is no device: raw keys
 * of the virtual grid (zynthian connects DBM's pad mode to it), note = x + 16 * y, note on =
 * down, off = up, channel 2 for rows 9-16; they go to the surface client (headless_devices.cc),
 * counted apart from the surface's keys, and are let go when nothing is connected any more.
 */
#include <jack/jack.h>
#include <jack/midiport.h>
#include <jack/ringbuffer.h>
#include <semaphore.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include "device_list.h"
#include "platform/linux/headless_devices.h"

#define MIDI_JACK_SLOTS 64
#define MIDI_JACK_RING 16384    // bytes each way per device
#define MIDI_JACK_MAX_EVENT 1024 // a longer sysex is dropped
#define MIDI_JACK_PATH "jack:"   // the paths of devices found in the graph
#define MIDI_INTERNAL_PATH "noodles:" // devices of Noodles' own windows

struct midi_jack_slot {
    std::atomic<int> active{0}; // the process callback may use it
    bool used = false;          // taken (under slot_lock)
    jack_port_t *in = nullptr, *out = nullptr;
    jack_ringbuffer_t *rx = nullptr, *tx = nullptr; // rx: JACK to the device thread; tx: the other way
    sem_t rx_ready;
    std::atomic<uint32_t> dropped{0};
};

static jack_client_t *mj_client;
static std::mutex mj_open_lock;
static midi_jack_slot mj_slots[MIDI_JACK_SLOTS];
static std::mutex slot_lock;
static std::atomic<uint64_t> mj_cycles{0};

// what the graph has: path -> the hardware ports and the device's name
struct midi_jack_found {
    std::string name, capture, playback;
};
static std::mutex found_lock;
static std::map<std::string, midi_jack_found> mj_found; // as last added to the device list

static std::map<std::string, midi_jack_slot *> mj_internal; // under found_lock
static std::mutex inject_lock;                              // one writer into a ring at a time

static sem_t mj_changed; // the graph changed: look again
static pthread_t mj_watch_tid;
static std::atomic<bool> mj_watching{false};

//--- the process callback

static int mj_process(jack_nframes_t nframes, void *) {
    for (int i = 0; i < MIDI_JACK_SLOTS; i++) {
        midi_jack_slot &s = mj_slots[i];
        if (!s.active.load(std::memory_order_acquire)) continue;
        if (s.in) {
            void *buf = jack_port_get_buffer(s.in, nframes);
            uint32_t n = jack_midi_get_event_count(buf);
            bool any = false;
            for (uint32_t e = 0; e < n; e++) {
                jack_midi_event_t ev;
                if (jack_midi_event_get(&ev, buf, e) != 0 || ev.size == 0 || ev.size > 0xffff) continue;
                uint16_t len = (uint16_t)ev.size;
                if (jack_ringbuffer_write_space(s.rx) < sizeof len + len) {
                    s.dropped.fetch_add(1, std::memory_order_relaxed);
                    continue;
                }
                jack_ringbuffer_write(s.rx, (const char *)&len, sizeof len);
                jack_ringbuffer_write(s.rx, (const char *)ev.buffer, len);
                any = true;
            }
            if (any) sem_post(&s.rx_ready);
        }
        if (s.out) {
            void *buf = jack_port_get_buffer(s.out, nframes);
            jack_midi_clear_buffer(buf);
            uint16_t len;
            while (jack_ringbuffer_read_space(s.tx) >= sizeof len) {
                jack_ringbuffer_peek(s.tx, (char *)&len, sizeof len);
                if (jack_ringbuffer_read_space(s.tx) < sizeof len + len) break;
                jack_ringbuffer_read_advance(s.tx, sizeof len);
                jack_midi_data_t *to = jack_midi_event_reserve(buf, 0, len);
                if (to) {
                    jack_ringbuffer_read(s.tx, (char *)to, len);
                } else {
                    jack_ringbuffer_read_advance(s.tx, len); // the port's buffer is full: lost
                }
            }
        }
    }
    mj_cycles.fetch_add(1, std::memory_order_release);
    return 0;
}

static void mj_graph_changed(jack_port_id_t, int, void *) {
    sem_post(&mj_changed);
}

static void mj_renamed(jack_port_id_t, const char *, const char *, void *) {
    sem_post(&mj_changed);
}

static void mj_shutdown(void *) {
    fprintf(stderr, "midi: the JACK server went away, no MIDI from now on\n");
    std::lock_guard<std::mutex> g(mj_open_lock);
    mj_client = nullptr;
}

static jack_client_t *mj_open(void) {
    std::lock_guard<std::mutex> g(mj_open_lock);
    if (mj_client) return mj_client;
    jack_status_t status;
    char name[32];
    jack_client_t *c = jack_client_open(norns_instance_name("matron-midi", name, sizeof name), JackNoStartServer, &status);
    if (!c) {
        fprintf(stderr, "midi: no JACK server, no MIDI\n");
        return nullptr;
    }
    sem_init(&mj_changed, 0, 0);
    jack_set_process_callback(c, mj_process, nullptr);
    jack_set_port_registration_callback(c, mj_graph_changed, nullptr);
    jack_set_port_rename_callback(c, mj_renamed, nullptr);
    jack_on_shutdown(c, mj_shutdown, nullptr);
    if (jack_activate(c) != 0) {
        fprintf(stderr, "midi: cannot activate the JACK client\n");
        jack_client_close(c);
        return nullptr;
    }
    mj_client = c;
    return c;
}

//--- a device's ports

// " in" / " out" after the device's name; JACK keeps the name's ':' apart from the client's
static jack_port_t *mj_register(const char *name, const char *suffix, unsigned long flags) {
    std::string port = std::string(name) + suffix;
    std::replace(port.begin(), port.end(), ':', ' ');
    size_t room = (size_t)jack_port_name_size() - strlen(jack_get_client_name(mj_client)) - 2;
    if (port.size() > room) port = port.substr(port.size() - room); // keep the end: "... 2 in"
    jack_port_t *p = jack_port_register(mj_client, port.c_str(), JACK_DEFAULT_MIDI_TYPE, flags, 0);
    if (!p) fprintf(stderr, "midi: cannot make the JACK port %s\n", port.c_str());
    return p;
}

// a slot with its ports (either may be skipped) and rings, connected to the hardware's ports
static midi_jack_slot *mj_slot_new(const char *name, const std::string &capture, const std::string &playback,
                                   bool in, bool out) {
    if (!mj_open()) return nullptr;
    std::lock_guard<std::mutex> g(slot_lock);
    midi_jack_slot *s = nullptr;
    for (auto &c : mj_slots) {
        if (!c.used) {
            s = &c;
            break;
        }
    }
    if (!s) {
        fprintf(stderr, "midi: too many devices, %s left out\n", name);
        return nullptr;
    }
    s->in = in ? mj_register(name, " in", JackPortIsInput) : nullptr;
    s->out = out ? mj_register(name, " out", JackPortIsOutput) : nullptr;
    if ((in && !s->in) || (out && !s->out)) {
        if (s->in) jack_port_unregister(mj_client, s->in);
        if (s->out) jack_port_unregister(mj_client, s->out);
        s->in = s->out = nullptr;
        return nullptr;
    }
    s->rx = jack_ringbuffer_create(MIDI_JACK_RING);
    s->tx = jack_ringbuffer_create(MIDI_JACK_RING);
    jack_ringbuffer_mlock(s->rx);
    jack_ringbuffer_mlock(s->tx);
    sem_init(&s->rx_ready, 0, 0);
    s->dropped = 0;
    s->used = true;
    s->active.store(1, std::memory_order_release);
    if (s->in && !capture.empty()) jack_connect(mj_client, capture.c_str(), jack_port_name(s->in));
    if (s->out && !playback.empty()) jack_connect(mj_client, jack_port_name(s->out), playback.c_str());
    return s;
}

static void mj_slot_free(midi_jack_slot *s) {
    if (!s) return;
    s->active.store(0, std::memory_order_release);
    // the process callback may be inside this slot: let two cycles pass (not if JACK is gone)
    uint64_t at = mj_cycles.load(std::memory_order_acquire);
    for (int i = 0; i < 200 && mj_client && mj_cycles.load(std::memory_order_acquire) < at + 2; i++) usleep(1000);
    std::lock_guard<std::mutex> g(slot_lock);
    if (mj_client) {
        if (s->in) jack_port_unregister(mj_client, s->in);
        if (s->out) jack_port_unregister(mj_client, s->out);
    }
    s->in = s->out = nullptr;
    jack_ringbuffer_free(s->rx);
    jack_ringbuffer_free(s->tx);
    s->rx = s->tx = nullptr;
    sem_destroy(&s->rx_ready);
    s->used = false;
}

//--- norns' device calls

unsigned int dev_midi_port_count(const char *path) {
    (void)path;
    return 1; // each port pair in the graph is a device of its own, named already
}

int dev_midi_init(void *self, unsigned int port_index, bool multiport_device) {
    (void)port_index;
    (void)multiport_device;
    struct dev_midi *midi = (struct dev_midi *)self;
    struct dev_common *base = (struct dev_common *)self;
    if (base->path && strncmp(base->path, MIDI_INTERNAL_PATH, strlen(MIDI_INTERNAL_PATH)) == 0) {
        midi->slot = mj_slot_new(base->name, "", "", false, false);
        if (!midi->slot) return -1;
        std::lock_guard<std::mutex> g(found_lock);
        mj_internal[base->path] = midi->slot;
        base->start = &dev_midi_start;
        base->deinit = &dev_midi_deinit;
        midi->clock_enabled = true;
        return 0;
    }
    midi_jack_found f;
    {
        std::lock_guard<std::mutex> g(found_lock);
        auto it = mj_found.find(base->path ? base->path : "");
        if (it == mj_found.end()) return -1;
        f = it->second;
    }
    midi->slot = mj_slot_new(base->name, f.capture, f.playback, !f.capture.empty(), !f.playback.empty());
    if (!midi->slot) return -1;
    base->start = midi->slot->in ? &dev_midi_start : NULL;
    base->deinit = &dev_midi_deinit;
    midi->clock_enabled = true;
    return 0;
}

int dev_midi_virtual_init(void *self) {
    struct dev_midi *midi = (struct dev_midi *)self;
    struct dev_common *base = (struct dev_common *)self;
    const char *name = base->name ? base->name : "virtual";
    const bool in = strcmp(name, "record") != 0; // record: only out (what zynthian records)
    midi->slot = mj_slot_new(name, "", "", in, true);
    if (!midi->slot) return -1;
    base->start = in ? &dev_midi_start : NULL;
    base->deinit = &dev_midi_deinit;
    midi->clock_enabled = true;
    return 0;
}

void dev_midi_deinit(void *self) {
    struct dev_midi *midi = (struct dev_midi *)self;
    if (midi->dev.path) {
        std::lock_guard<std::mutex> g(found_lock);
        std::lock_guard<std::mutex> h(inject_lock);
        mj_internal.erase(midi->dev.path);
    }
    mj_slot_free(midi->slot);
    midi->slot = nullptr;
}

void *dev_midi_start(void *self) {
    struct dev_midi *midi = (struct dev_midi *)self;
    midi_jack_slot *s = midi->slot;
    midi_input_state_t state;
    memset(&state, 0, sizeof state);
    uint8_t event[MIDI_JACK_MAX_EVENT];
    for (;;) {
        sem_wait(&s->rx_ready); // a cancellation point: dev_delete stops the thread here
        uint16_t len;
        while (jack_ringbuffer_read_space(s->rx) >= sizeof len) {
            jack_ringbuffer_peek(s->rx, (char *)&len, sizeof len);
            if (jack_ringbuffer_read_space(s->rx) < sizeof len + len) break;
            jack_ringbuffer_read_advance(s->rx, sizeof len);
            if (len > sizeof event) {
                jack_ringbuffer_read_advance(s->rx, len);
                continue;
            }
            jack_ringbuffer_read(s->rx, (char *)event, len);
            // the parser reads its own buffer, DEV_MIDI_INPUT_BUFFER_SIZE bytes at a time
            for (uint16_t at = 0; at < len;) {
                uint16_t n = std::min<uint16_t>(len - at, DEV_MIDI_INPUT_BUFFER_SIZE);
                memcpy(state.buffer, event + at, n);
                dev_midi_consume_buffer(&state, n, midi);
                at += n;
            }
        }
        uint32_t lost = s->dropped.exchange(0, std::memory_order_relaxed);
        if (lost) fprintf(stderr, "midi: %u events lost on %s (norns did not keep up)\n", lost, midi->dev.name);
    }
    return NULL;
}

// one JACK event per message: a sysex whole, everything else by its status byte (running
// status as norns sends it is not used)
ssize_t dev_midi_send(void *self, uint8_t *data, size_t n) {
    struct dev_midi *midi = (struct dev_midi *)self;
    midi_jack_slot *s = midi->slot;
    if (!s || !s->out) return -1;
    size_t at = 0;
    while (at < n) {
        size_t len;
        if (data[at] == 0xf0) {
            len = 1;
            while (at + len < n && data[at + len - 1] != 0xf7) len++;
        } else if (data[at] & 0x80) {
            len = std::min<size_t>(midi_msg_len(data[at]), n - at);
        } else {
            len = 1; // a stray data byte: on its own
        }
        if (len > MIDI_JACK_MAX_EVENT || jack_ringbuffer_write_space(s->tx) < sizeof(uint16_t) + len) return -1;
        uint16_t l = (uint16_t)len;
        jack_ringbuffer_write(s->tx, (const char *)&l, sizeof l);
        jack_ringbuffer_write(s->tx, (const char *)data + at, len);
        at += len;
    }
    return (ssize_t)n;
}

size_t midi_jack_input_names(char *out, size_t size) {
    std::vector<std::string> names;
    {
        std::lock_guard<std::mutex> g(found_lock);
        for (auto &f : mj_found)
            if (!f.second.capture.empty()) names.push_back(f.second.name);
    }
    std::sort(names.begin(), names.end());
    std::string all;
    for (auto &n : names) all += n + "\n";
    if (size) snprintf(out, size, "%s", all.c_str());
    return all.size();
}

void midi_jack_inject(const char *path, const uint8_t *data, size_t n) {
    std::lock_guard<std::mutex> g(found_lock);
    auto it = mj_internal.find(path);
    if (it == mj_internal.end() || n == 0 || n > 0xffff) return;
    midi_jack_slot *s = it->second;
    std::lock_guard<std::mutex> h(inject_lock);
    uint16_t len = (uint16_t)n;
    if (jack_ringbuffer_write_space(s->rx) < sizeof len + len) return;
    jack_ringbuffer_write(s->rx, (const char *)&len, sizeof len);
    jack_ringbuffer_write(s->rx, (const char *)data, len);
    sem_post(&s->rx_ready);
}

//--- devices from the graph

// "Midi-Bridge:Scarlett 18i20 USB: MIDI 1 (capture)": the device "Scarlett 18i20 USB", the port
// "MIDI 1", playing ("capture") into the graph. "BLE MIDI 1:out": the device "BLE MIDI 1"
static void mj_parse(const char *full, bool from_device, std::string *key, std::string *device) {
    std::string s(full);
    const std::string bridge = "Midi-Bridge:";
    for (const char *dir : {" (capture)", " (playback)"}) {
        size_t d = strlen(dir);
        if (s.size() > d && s.compare(s.size() - d, d, dir) == 0) s.erase(s.size() - d);
    }
    if (s.compare(0, bridge.size(), bridge) == 0) {
        std::string rest = s.substr(bridge.size());
        size_t colon = rest.find(':');
        *device = colon == std::string::npos ? rest : rest.substr(0, colon);
        *key = rest;
    } else {
        size_t colon = s.find(':');
        std::string client = s.substr(0, colon), port = colon == std::string::npos ? "" : s.substr(colon + 1);
        // a client with one "in" and one "out" (or capture/playback) is one device
        if (port == "in" || port == "out" || port == "capture" || port == "playback" || port == "midi_in" ||
            port == "midi_out") {
            *key = client;
        } else {
            *key = s;
        }
        *device = client;
    }
    (void)from_device;
}

static void mj_scan(void) {
    jack_client_t *c = mj_client;
    if (!c) return;
    std::map<std::string, midi_jack_found> now;
    std::map<std::string, std::vector<std::string>> ports_of; // device -> keys, for the numbers
    const char **ports = jack_get_ports(c, NULL, JACK_DEFAULT_MIDI_TYPE, JackPortIsPhysical);
    for (int i = 0; ports && ports[i]; i++) {
        jack_port_t *p = jack_port_by_name(c, ports[i]);
        if (!p || jack_port_is_mine(c, p)) continue;
        if (strstr(ports[i], "Midi Through")) continue; // ALSA's loopback, no device
        bool from_device = jack_port_flags(p) & JackPortIsOutput;
        std::string key, device;
        mj_parse(ports[i], from_device, &key, &device);
        midi_jack_found &f = now[MIDI_JACK_PATH + key];
        f.name = device;
        (from_device ? f.capture : f.playback) = ports[i];
        auto &keys = ports_of[device];
        if (std::find(keys.begin(), keys.end(), key) == keys.end()) keys.push_back(key);
    }
    if (ports) jack_free(ports);
    // as norns names a device's ports: "name", or "name 1", "name 2" when it has several
    for (auto &d : ports_of) {
        if (d.second.size() < 2) continue;
        std::sort(d.second.begin(), d.second.end());
        for (size_t i = 0; i < d.second.size(); i++)
            now[MIDI_JACK_PATH + d.second[i]].name = d.first + " " + std::to_string(i + 1);
    }

    std::vector<std::string> gone;
    std::vector<std::pair<std::string, std::string>> added;
    {
        std::lock_guard<std::mutex> g(found_lock);
        for (auto &old : mj_found) {
            auto it = now.find(old.first);
            if (it == now.end() || it->second.name != old.second.name || it->second.capture != old.second.capture ||
                it->second.playback != old.second.playback)
                gone.push_back(old.first);
        }
        for (auto &n : now) {
            auto it = mj_found.find(n.first);
            if (it == mj_found.end() || std::find(gone.begin(), gone.end(), n.first) != gone.end())
                added.emplace_back(n.first, n.second.name);
        }
    }
    for (auto &path : gone) {
        fprintf(stderr, "midi: %s gone\n", path.c_str() + strlen(MIDI_JACK_PATH));
        dev_list_remove(DEV_TYPE_MIDI, path.c_str());
        std::lock_guard<std::mutex> g(found_lock);
        mj_found.erase(path);
    }
    for (auto &a : added) {
        {
            std::lock_guard<std::mutex> g(found_lock);
            mj_found[a.first] = now[a.first];
        }
        fprintf(stderr, "midi: adding %s\n", a.second.c_str());
        dev_list_add(DEV_TYPE_MIDI, a.first.c_str(), strdup(a.second.c_str()), NULL);
    }
}

static void *mj_watch(void *) {
    pthread_setname_np(pthread_self(), "midi_watch");
    mj_scan();
    while (mj_watching) {
        sem_wait(&mj_changed);
        // a device brings its ports one after another: let them all arrive first
        usleep(100000);
        while (sem_trywait(&mj_changed) == 0) {
        }
        if (mj_watching) mj_scan();
    }
    return NULL;
}

//--- grid in: raw keys of the virtual grid

static midi_jack_slot *grid_slot;
static pthread_t grid_tid;

static void *grid_in_run(void *) {
    midi_jack_slot *s = grid_slot;
    bool connected = false;
    for (;;) {
        struct timespec t;
        clock_gettime(CLOCK_REALTIME, &t);
        t.tv_nsec += 250 * 1000000L;
        if (t.tv_nsec >= 1000000000L) {
            t.tv_sec++;
            t.tv_nsec -= 1000000000L;
        }
        sem_timedwait(&s->rx_ready, &t);
        uint16_t len;
        while (jack_ringbuffer_read_space(s->rx) >= sizeof len) {
            jack_ringbuffer_read(s->rx, (char *)&len, sizeof len);
            uint8_t m[3] = {0, 0, 0};
            size_t n = len < 3 ? len : 3;
            jack_ringbuffer_read(s->rx, (char *)m, n);
            if (len > n) jack_ringbuffer_read_advance(s->rx, len - n);
            const uint8_t kind = m[0] & 0xf0, ch = m[0] & 0x0f;
            if ((kind != 0x90 && kind != 0x80) || n < 3 || ch > 1) continue;
            headless_grid_in(m[1] & 15, (m[1] >> 4) + 8 * ch, kind == 0x90 && m[2] > 0);
        }
        // nothing connected any more (the pad mode left this norns): its keys up
        const bool now = mj_client && jack_port_connected(s->in) > 0;
        if (connected && !now) headless_grid_in_release();
        connected = now;
    }
    return NULL;
}

void midi_jack_grid_in_start(void) {
    if (grid_slot) return;
    grid_slot = mj_slot_new("grid", "", "", true, false);
    if (!grid_slot) return;
    pthread_create(&grid_tid, NULL, grid_in_run, NULL);
    pthread_setname_np(grid_tid, "grid_in");
}

void midi_jack_watch_start(void) {
    // NORNS_MIDI=virtual: only the virtual device (something else, zynthian, owns the controllers
    // and routes MIDI to matron-midi-N:virtual in)
    const char *only = getenv("NORNS_MIDI");
    if (only && strcmp(only, "virtual") == 0) {
        fprintf(stderr, "midi: NORNS_MIDI=virtual: the physical MIDI ports are left alone\n");
        return;
    }
    if (!mj_open() || mj_watching) return;
    mj_watching = true;
    pthread_create(&mj_watch_tid, NULL, mj_watch, NULL);
}

void midi_jack_watch_stop(void) {
    if (!mj_watching) return;
    mj_watching = false;
    sem_post(&mj_changed);
    pthread_join(mj_watch_tid, NULL);
}
