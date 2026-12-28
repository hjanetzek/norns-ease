/*
 * headless_devices.cc: the virtual grid, arc and crow and the X/Y pad when norns runs with no
 * window (NORNS_HEADLESS, norns-engine), for a host that shows them itself. The Noodles window has
 * its own (sdl_window.cc, vpanes.cc), with its panes, the hardware norns and a real grid's mirror.
 *
 * The grid, arc, K1-K3, E1-E3 and the screen: an ease-mpe surface (easempe_surface.h 1.1, ease-mpe's
 * doc/CONTROL_SURFACE_PLAN.md). norns makes the file (surface-norns-<instance>.shm) and is its
 * client: it writes the lights, the grid_labels mod's names (grid_labels.cc), the screen as its
 * display list (screen_dlist.cc calls headless_surface_display) and its heartbeat; a host (ease-mpe)
 * claims the file, shows them, and writes key, ring, button and knob events into the file's ring,
 * which a thread here waits on (a futex: no polling). The virtual devices are plugged while the host
 * is alive and offers them (GRID_PLUGGED, ARC_PLUGGED), at the size it asks for; buttons and knobs
 * go to norns' keys and encoders.
 *
 * The crow, the X/Y pad and the parameters: the remote protocol (plugin/remote_protocol.h, UDP),
 * the crow's state in the shared memory's CROW block (remote.c), the pad's slots in PARAMS. A host
 * keeps the crow plugged by saying so again and again (SN_CROW_PLUG, n 0 or 1, value 1);
 * value 0, or no word for PLUG_LAPSE_MS, unplugs it.
 */
#include <easempe_surface.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <atomic>

#include "../../../../plugin/norns_instance.h"
#include "../../../../plugin/remote_protocol.h"
#include "device_common.h"
#include "device_list.h"
#include "event_types.h"
#include "events.h"
#include "grid_labels.h"
#include "headless_devices.h"
#include "device/device_midi.h"
#include "remote.h"
#include "vcrow_device.h"
#include "vgrid_device.h"

#define PLUG_LAPSE_MS 3000
#define ARC_TICKS_PER_TURN ((double)EASEMPE_SURFACE_TICKS_PER_TURN)

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER; // the devices, and writing the surface
static easempe_surface *surf;
static char surf_path[600];
static vgrid_device_t *grid, *arc;
static int grid_size = 2;                 // vgrid_sizes: 1 8x8, 2 16x8, 3 16x16
// the grid keys down (bit x of row y) per input: the surface, grid_in (zynthian's DBM pad mode).
// norns has a key down while any input holds it
enum { SRC_SURFACE, SRC_GRID_IN, SRC_COUNT };
static uint32_t held_by[SRC_COUNT][VGRID_MAX];
static uint32_t held_row(int y) {
    uint32_t m = 0;
    for (int s = 0; s < SRC_COUNT; s++) m |= held_by[s][y];
    return m;
}
static double arc_turns[VARC_RINGS];
static int arc_pushed;
static uint32_t labels_shown;             // grid_labels' version in the surface
static uint32_t buttons_down;             // K1-K3 down (bit n: K(n+1)), as norns has them
static std::atomic<bool> controls_on;     // norns is ready: K1-K3, E1-E3 before it are ignored
static std::atomic<int> grid_dirty, arc_dirty;
static vcrow_device_t *crow;
static uint64_t crow_until[2];
static double crow_in[VCROW_INPUTS]; // the inputs, as the host set them (kept over an unplug)

static void run_lua(const char *line) {
    union event_data *ev = event_data_new(EVENT_EXEC_CODE_LINE);
    ev->exec_code_line.line = strdup(line);
    event_post(ev);
}

static uint64_t now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000u + (uint64_t)t.tv_nsec / 1000000u;
}

//--- writing the surface (under lock: one writer per block)

#define BODY(block, type) ((char *)&(block) + sizeof(easempe_surface_block))
#define BODY_SIZE(type) (offsetof(type, reserved) - sizeof(easempe_surface_block))

static void publish_grid(void) {
    easempe_surface_grid g;
    memset(&g, 0, sizeof g);
    if (grid) {
        uint8_t level[VGRID_MAX][VGRID_MAX];
        int intensity;
        vgrid_levels(grid, level, &intensity);
        g.cols = (uint32_t)vgrid_sizes[grid_size][0];
        g.rows = (uint32_t)vgrid_sizes[grid_size][1];
        g.intensity = (uint32_t)intensity;
        for (int y = 0; y < VGRID_MAX; y++) memcpy(g.level[y], level[y], VGRID_MAX);
    }
    easempe_surface_update(&surf->grid.h, BODY(surf->grid, easempe_surface_grid), BODY(g, easempe_surface_grid),
                           BODY_SIZE(easempe_surface_grid));
}

static void publish_arc(void) {
    easempe_surface_arc a;
    memset(&a, 0, sizeof a);
    for (int n = 0; n < EASEMPE_SURFACE_RINGS; n++) a.dot[n] = -1.0f;
    if (arc) {
        uint8_t ring[VARC_RINGS][VARC_LEDS];
        int intensity;
        vgrid_rings(arc, ring, &intensity);
        a.rings = VARC_RINGS;
        a.intensity = (uint32_t)intensity;
        memcpy(a.level, ring, sizeof a.level);
        for (int n = 0; n < VARC_RINGS; n++) a.dot[n] = (float)(arc_turns[n] - floor(arc_turns[n]));
    }
    easempe_surface_update(&surf->arc.h, BODY(surf->arc, easempe_surface_arc), BODY(a, easempe_surface_arc),
                           BODY_SIZE(easempe_surface_arc));
}

static void publish_labels(void) {
    if (grid_labels_version() == labels_shown) return;
    static grid_labels_t g;
    static easempe_surface_labels l;
    labels_shown = grid_labels_get(&g);
    memset(&l, 0, sizeof l);
    l.cols = (uint32_t)g.cols;
    l.rows = (uint32_t)g.rows;
    l.script_kind = !g.cols ? EASEMPE_SURFACE_SCRIPT_NONE
                            : (g.from_overlay ? EASEMPE_SURFACE_SCRIPT_OVERLAY : EASEMPE_SURFACE_SCRIPT_OWN);
    memcpy(l.script, g.script, sizeof l.script);
    memcpy(l.title, g.title, sizeof l.title);
    l.group_count = (uint32_t)g.group_count;
    for (int i = 0; i < g.group_count; i++) {
        easempe_surface_group *d = &l.group[i];
        d->x1 = g.group[i].x1, d->y1 = g.group[i].y1, d->x2 = g.group[i].x2, d->y2 = g.group[i].y2;
        d->style = EASEMPE_SURFACE_GROUP_OUTLINE;
        memcpy(d->name, g.group[i].name, sizeof d->name);
    }
    static_assert(GRID_LABELS_NAME == EASEMPE_SURFACE_LABEL && GRID_LABELS_MAX == EASEMPE_SURFACE_GRID_COLS,
                  "grid_labels.h and easempe_surface.h agree");
    memcpy(l.key, g.key, sizeof l.key);
    easempe_surface_update(&surf->labels.h, BODY(surf->labels, easempe_surface_labels),
                           BODY(l, easempe_surface_labels), BODY_SIZE(easempe_surface_labels));
}

// (under lock) what the devices' threads couldn't write themselves
static void publish_pending(void) {
    if (grid_dirty.exchange(0)) publish_grid();
    if (arc_dirty.exchange(0)) publish_arc();
}

// unlock, and publish what came meanwhile: a device thread that found the lock taken left it dirty
static void devices_unlock(void) {
    do {
        publish_pending();
        pthread_mutex_unlock(&lock);
    } while ((grid_dirty.load() || arc_dirty.load()) && pthread_mutex_trylock(&lock) == 0);
}

// from the devices' threads: their lights. only tried: vgrid_close (under lock) may wait for the
// very thread that calls this
static void grid_changed(void *) {
    grid_dirty = 1;
    if (surf && pthread_mutex_trylock(&lock) == 0) devices_unlock();
}

static void arc_changed(void *) {
    arc_dirty = 1;
    if (surf && pthread_mutex_trylock(&lock) == 0) devices_unlock();
}

static void crow_changed(void *) {
    if (pthread_mutex_trylock(&lock) != 0) return;
    if (crow) {
        static vcrow_view_t v;
        vcrow_view(crow, &v);
        remote_crow(1, v.in, v.out, v.mode, v.scope_min, v.scope_max);
    }
    pthread_mutex_unlock(&lock);
}

static void sync_crow(uint64_t now) {
    const bool wanted = crow_until[0] > now || crow_until[1] > now;
    if (!wanted && crow) {
        dev_list_remove(DEV_TYPE_CROW, vcrow_path(crow));
        vcrow_close(crow);
        crow = NULL;
        remote_crow(0, NULL, NULL, NULL, NULL, NULL);
    } else if (wanted && !crow) {
        // the firmware is norns' own lua/core/crow/virtual.lua, in the norns home
        const char *home = getenv("HOME");
        char lua_dir[600];
        snprintf(lua_dir, sizeof lua_dir, "%s/norns/lua", home ? home : ".");
        crow = vcrow_open(lua_dir, crow_changed, NULL);
        if (!crow) return;
        for (int n = 0; n < VCROW_INPUTS; n++) vcrow_set_input(crow, n, crow_in[n]);
        dev_list_add(DEV_TYPE_CROW, vcrow_path(crow), strdup("crow (virtual)"), NULL);
    }
}

static void control(int kind, int n, int value) {
    const uint64_t now = now_ms();
    bool crow_news = false;
    pthread_mutex_lock(&lock);
    switch (kind) {
    case SN_CROW_PLUG:
        if (n == 0 || n == 1) crow_until[n] = value ? now + PLUG_LAPSE_MS : 0;
        sync_crow(now);
        crow_news = true;
        break;
    case SN_CROW_IN: // millivolts
        if (n >= 1 && n <= VCROW_INPUTS) {
            const double v = value / 1000.0;
            crow_in[n - 1] = v < -5 ? -5 : (v > 10 ? 10 : v);
            if (crow) vcrow_set_input(crow, n - 1, crow_in[n - 1]);
            crow_news = true;
        }
        break;
    // the X/Y pad, as the window's (lua/core/menu.lua): a way moved (n 1 X, 2 Y, value 0-10000),
    // a slot's parameter (n slot 1-6, value params' index, 0 none), how much it moves it (0-100)
    case SN_XY: {
        char line[48];
        const double v = value < 0 ? 0 : value > 10000 ? 1 : value / 10000.0;
        snprintf(line, sizeof line, n == 1 ? "_norns.xy(%.4f, nil)" : "_norns.xy(nil, %.4f)", v);
        run_lua(line);
        break;
    }
    case SN_XY_MAP:
    case SN_XY_DEPTH: {
        if (n < 1 || n > 6) break;
        char line[48];
        snprintf(line, sizeof line, kind == SN_XY_MAP ? "_norns.xy_assign(%d, %d)" : "_norns.xy_amount(%d, %d)", n, value);
        run_lua(line);
        break;
    }
    case SN_PARAMS: { // the knob list again, with the X/Y pad's slots (the PARAMS block)
        char line[48];
        snprintf(line, sizeof line, "_norns.knob_params(%d)", n ? n : 1);
        run_lua(line);
        break;
    }
    default:
        break;
    }
    pthread_mutex_unlock(&lock);
    if (crow_news) crow_changed(NULL);
}

// a crow plug that is not said again lapses
static void *lapse(void *) {
    pthread_setname_np(pthread_self(), "headless_devs");
    for (;;) {
        usleep(250000);
        pthread_mutex_lock(&lock);
        sync_crow(now_ms());
        pthread_mutex_unlock(&lock);
        crow_changed(NULL); // the crow says nothing while nothing moves: its block is written here too
    }
    return NULL;
}

//--- the ease-mpe surface: the grid and arc

// (under lock) the virtual grid plugged in or out (norns lets go of a device before it goes)
static void grid_plug(bool wanted) {
    if (!wanted && grid) {
        for (int y = 0; y < VGRID_MAX; y++)
            for (int x = 0; x < VGRID_MAX; x++)
                if (held_row(y) & (1u << x)) vgrid_key(grid, x, y, 0);
        memset(held_by, 0, sizeof held_by);
        dev_list_remove(DEV_TYPE_MONOME, vgrid_path(grid));
        vgrid_close(grid);
        grid = NULL;
    } else if (wanted && !grid) {
        grid = vgrid_open("virtual grid", vgrid_sizes[grid_size][0], vgrid_sizes[grid_size][1], grid_changed, NULL);
        if (grid) dev_list_add(DEV_TYPE_MONOME, vgrid_path(grid), strdup("virtual grid"), NULL);
    }
    grid_dirty = 1;
}

static void arc_plug(bool wanted) {
    if (!wanted && arc) {
        for (int n = 0; n < VARC_RINGS; n++)
            if (arc_pushed & (1 << n)) vgrid_enc_key(arc, n, 0);
        arc_pushed = 0;
        dev_list_remove(DEV_TYPE_MONOME, vgrid_path(arc));
        vgrid_close(arc);
        arc = NULL;
    } else if (wanted && !arc) {
        arc = vgrid_open_arc("monome arc virtual", VARC_RINGS, arc_changed, NULL);
        if (arc) dev_list_add(DEV_TYPE_MONOME, vgrid_path(arc), strdup("monome arc virtual"), NULL);
    }
    arc_dirty = 1;
}

// (under lock) a grid key from one input; norns gets the down when the first input presses it
// and the up when the last lets go
static void grid_key(int src, int x, int y, bool down) {
    if (!grid || x < 0 || y < 0 || x >= vgrid_sizes[grid_size][0] || y >= vgrid_sizes[grid_size][1]) return;
    const uint32_t bit = 1u << x;
    const bool was = held_row(y) & bit;
    if (down) held_by[src][y] |= bit;
    else held_by[src][y] &= ~bit;
    const bool now = held_row(y) & bit;
    if (was != now) vgrid_key(grid, x, y, now);
}

static void ring_key(int n, bool down) {
    if (!arc || n < 0 || n >= VARC_RINGS) return;
    const int bit = 1 << n;
    if (!!(arc_pushed & bit) == down) return;
    arc_pushed ^= bit;
    vgrid_enc_key(arc, n, down);
}

// (under lock) norns' key n+1 (K1-K3) down or up, as the device's keys come
static void button(int n, bool down) {
    if (n < 0 || n >= 3 || (down && !controls_on.load(std::memory_order_acquire))) return;
    const uint32_t bit = 1u << n;
    if (!!(buttons_down & bit) == down) return;
    buttons_down ^= bit;
    union event_data *ev = event_data_new(EVENT_KEY);
    ev->key.n = (uint8_t)(n + 1);
    ev->key.val = down ? 1 : 0;
    event_post(ev);
}

// norns' encoder n+1 (E1-E3) turned: a step at a time in signed bytes
static void knob(int n, int steps) {
    if (n < 0 || n >= 3 || !controls_on.load(std::memory_order_acquire)) return;
    while (steps != 0) {
        const int d = steps < -127 ? -127 : (steps > 127 ? 127 : steps);
        union event_data *ev = event_data_new(EVENT_ENC);
        ev->enc.n = (uint8_t)(n + 1);
        ev->enc.delta = (int8_t)d;
        event_post(ev);
        steps -= d;
    }
}

static void buttons_up(void) {
    for (int n = 0; n < 3; n++) button(n, false);
}

// (under lock) the host's held keys after events were lost (the ring was full): norns' keys follow
static void resync_held(void) {
    easempe_surface_held h;
    if (!easempe_surface_read(&surf->held.h, &surf->held, &h, sizeof h, NULL)) return;
    for (int y = 0; y < VGRID_MAX; y++)
        for (int x = 0; x < VGRID_MAX; x++) grid_key(SRC_SURFACE, x, y, (h.key[y] >> x) & 1u);
    for (int n = 0; n < VARC_RINGS; n++) ring_key(n, (h.ring_keys >> n) & 1u);
    uint32_t mask;
    if (easempe_surface_read_buttons_held(surf, &mask))
        for (int n = 0; n < 3; n++) button(n, (mask >> n) & 1u);
}

static void surface_event(const easempe_surface_event *e) {
    switch (e->kind) {
    case EASEMPE_EV_KEY:
        grid_key(SRC_SURFACE, e->x, e->y, e->value != 0);
        break;
    case EASEMPE_EV_ENC: // ticks, 1024 to the turn
        if (arc && e->x < VARC_RINGS && e->value) {
            vgrid_enc(arc, e->x, e->value);
            arc_turns[e->x] += e->value / ARC_TICKS_PER_TURN;
            arc_dirty = 1;
        }
        break;
    case EASEMPE_EV_ENC_KEY:
        ring_key(e->x, e->value != 0);
        break;
    case EASEMPE_EV_BUTTON:
        button(e->x, e->value != 0);
        break;
    case EASEMPE_EV_KNOB:
        knob(e->x, e->value);
        break;
    case EASEMPE_EV_RESET: // every key the surface holds up (not grid_in's)
        buttons_up();
        for (int y = 0; y < VGRID_MAX; y++)
            for (int x = 0; x < VGRID_MAX; x++) grid_key(SRC_SURFACE, x, y, false);
        for (int n = 0; n < VARC_RINGS; n++) ring_key(n, false);
        break;
    default:
        break;
    }
}

// (under lock) what the host offers now: the devices plugged or not, the grid's size
static void follow_host(uint64_t now) {
    easempe_surface_header *h = &surf->header;
    const bool alive = easempe_surface_load(&h->host_pid) && easempe_surface_alive(&h->host_heartbeat_ms, now);
    const uint32_t flags = alive ? easempe_surface_load(&h->host_flags) : 0;
    // the size the host asks for, if norns has it
    const uint32_t cols = easempe_surface_load(&h->grid_request_cols), rows = easempe_surface_load(&h->grid_request_rows);
    for (int i = 1; i <= 3; i++) {
        if ((uint32_t)vgrid_sizes[i][0] == cols && (uint32_t)vgrid_sizes[i][1] == rows && i != grid_size) {
            grid_size = i;
            if (grid) grid_plug(false); // plugged again at that size, below
        }
    }
    easempe_surface_store(&h->grid_wanted_cols, (uint32_t)vgrid_sizes[grid_size][0]);
    easempe_surface_store(&h->grid_wanted_rows, (uint32_t)vgrid_sizes[grid_size][1]);
    grid_plug(flags & EASEMPE_SURFACE_GRID_PLUGGED);
    arc_plug(flags & EASEMPE_SURFACE_ARC_PLUGGED);
    if (!alive) buttons_up(); // a host that went away lets go
}

// waits for the host's events (no polling); at least every heartbeat: the heartbeat, the host's
// offer, the labels
static void *surface_run(void *) {
    pthread_setname_np(pthread_self(), "easempe_surface");
    uint32_t dropped = easempe_surface_load(&surf->ring.dropped);
    uint64_t beat_at = 0;
    for (;;) {
        easempe_surface_wait(surf, (int)EASEMPE_SURFACE_HEARTBEAT_MS);
        const uint64_t now = now_ms();
        pthread_mutex_lock(&lock);
        if (now - beat_at >= EASEMPE_SURFACE_HEARTBEAT_MS) {
            beat_at = now;
            easempe_surface_heartbeat(&surf->header.client_heartbeat_ms);
            follow_host(now);
        }
        easempe_surface_event e;
        while (easempe_surface_pop(surf, &e)) surface_event(&e);
        const uint32_t d = easempe_surface_load(&surf->ring.dropped);
        if (d != dropped) {
            dropped = d;
            resync_held();
        }
        publish_labels();
        devices_unlock();
    }
    return NULL;
}

// published also while no host shows it: one that comes has the last frame
void headless_surface_display(const void *data, size_t length) {
    if (surf) easempe_surface_display_publish(surf, data, (uint32_t)length);
}

// norns' startup is over: READY tells the host (which shows K1-K3, E1-E3 as usable from then on);
// before its menu is set up a key would only raise errors in menu.lua, so they're dropped until then
void headless_surface_ready(int ready) {
    controls_on.store(ready != 0, std::memory_order_release);
    if (surf && ready)
        easempe_surface_store(&surf->header.client_state, EASEMPE_SURFACE_READY);
}

// grid_in (device_midi_jack.inc): a key from zynthian's DBM pad mode, or all of grid_in's keys up
void headless_grid_in(int x, int y, int down) {
    pthread_mutex_lock(&lock);
    grid_key(SRC_GRID_IN, x, y, down != 0);
    devices_unlock();
}

void headless_grid_in_release(void) {
    pthread_mutex_lock(&lock);
    for (int y = 0; y < VGRID_MAX; y++)
        for (int x = 0; x < VGRID_MAX; x++)
            if (held_by[SRC_GRID_IN][y] & (1u << x)) grid_key(SRC_GRID_IN, x, y, false);
    devices_unlock();
}

// the grid_labels mod changed the names (matron's thread): the surface thread wakes to publish them
static void labels_wake(void) {
    if (surf) easempe_surface_wake(surf);
}

// the file goes with norns
static void surface_end(void) {
    if (!surf) return;
    easempe_surface_store(&surf->header.client_state, EASEMPE_SURFACE_STOPPED);
    unlink(surf_path);
}

static void surface_start(void) {
    const int instance = norns_instance();
    if (!easempe_surface_path(surf_path, sizeof surf_path, "norns", (unsigned)instance, 1)) {
        fprintf(stderr, "easempe surface: no directory for its file\n");
        return;
    }
    surf = easempe_surface_create(surf_path, "norns", (unsigned)instance,
                                  EASEMPE_SURFACE_F_GRID | EASEMPE_SURFACE_F_ARC | EASEMPE_SURFACE_F_LABELS |
                                      EASEMPE_SURFACE_F_BUTTONS | EASEMPE_SURFACE_F_KNOBS | EASEMPE_SURFACE_F_DISPLAY);
    if (!surf) {
        perror("easempe surface");
        return;
    }
    easempe_surface_header *h = &surf->header;
    snprintf(h->client_title, sizeof h->client_title, "norns %d", instance);
    h->grid_wanted_cols = (uint32_t)vgrid_sizes[grid_size][0];
    h->grid_wanted_rows = (uint32_t)vgrid_sizes[grid_size][1];
    h->arc_wanted_rings = VARC_RINGS;
    // K1-K3 (K1 a modifier, held with the others) and E1-E3
    static easempe_surface_controls c;
    c = surf->controls;
    c.button_count = 3;
    c.knob_count = 3;
    for (int i = 0; i < 3; i++) {
        snprintf(c.button[i], sizeof c.button[i], "K%d", i + 1);
        snprintf(c.knob[i], sizeof c.knob[i], "E%d", i + 1);
    }
    c.button_flags[0] = EASEMPE_SURFACE_BUTTON_MODIFIER;
    easempe_surface_set_controls(surf, &c);
    // the screen: norns' display list, its fonts in the norns home's resources (run.sh's HOME)
    const char *home = getenv("HOME");
    char resources[600];
    snprintf(resources, sizeof resources, "%s/norns/resources", home ? home : ".");
    easempe_surface_set_display(surf, EASEMPE_SURFACE_DISPLAY_NORNS_ND, 128, 64, resources);
    // client_state stays STARTING (the file's) until norns' startup is over: headless_surface_ready
    atexit(surface_end);
    grid_labels_listen(labels_wake);
    fprintf(stderr, "easempe surface: %s\n", surf_path);
    pthread_t t;
    pthread_create(&t, NULL, surface_run, NULL);
    pthread_detach(t);
}

extern "C" void headless_devices_start(void) {
#ifndef NORNS_ENGINE
    const char *headless = getenv("NORNS_HEADLESS");
    if (!headless || !strcmp(headless, "0")) return; // the window has its own
#endif
    surface_start();
    midi_jack_grid_in_start(); // zynthian's DBM pad mode: raw grid keys
    remote_init(control);
    pthread_t t;
    pthread_create(&t, NULL, lapse, NULL);
    pthread_detach(t);
}
