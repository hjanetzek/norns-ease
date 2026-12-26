/*
 * headless_devices.cc: the virtual grid, arc and crow and the X/Y pad when norns runs with no
 * window (NORNS_HEADLESS), for a host that shows them itself (zynthian's norns widget): plugged in
 * and played through the remote protocol (plugin/remote_protocol.h, UDP), what they show in the
 * shared memory's GRID, ARC and CROW blocks (remote.c); the X/Y pad's slots in the PARAMS block
 * (SN_PARAMS asks for it). The Noodles window has its own (sdl_window.cc, vpanes.cc), with its
 * panes, the hardware norns and a real grid's mirror.
 *
 * A host keeps a device plugged by saying so again and again (SN_GRID_PLUG / SN_ARC_PLUG, n 0 or
 * 1, value 1, about once a second); value 0, or no word for PLUG_LAPSE_MS, unplugs it. Both n
 * count: the device stays while either wants it.
 */
#include <pthread.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "../../../../plugin/remote_protocol.h"
#include "device_common.h"
#include "device_list.h"
#include "event_types.h"
#include "events.h"
#include "remote.h"
#include "vcrow_device.h"
#include "vgrid_device.h"
#include "vgrid_device.h"

#define PLUG_LAPSE_MS 3000
#define ARC_TICKS_PER_TURN 1024.0

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static vgrid_device_t *grid, *arc;
static int grid_size = 2; // vgrid_sizes: 1 8x8, 2 16x8, 3 16x16
static uint64_t grid_until[2], arc_until[2]; // ms: each n's plug holds until then (0: not plugged)
static double arc_turns[VARC_RINGS];
static int arc_pushed;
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

// from the devices' threads: their lights to the shared memory. only tried: vgrid_close (under
// lock) may wait for the very thread that calls this; the lapse thread publishes them anyway
static void grid_changed(void *) {
    if (pthread_mutex_trylock(&lock) != 0) return;
    if (grid) {
        uint8_t level[VGRID_MAX][VGRID_MAX];
        int intensity;
        vgrid_levels(grid, level, &intensity);
        remote_grid(vgrid_sizes[grid_size][0], vgrid_sizes[grid_size][1], &level[0][0], intensity);
    }
    pthread_mutex_unlock(&lock);
}

static void arc_changed(void *) {
    if (pthread_mutex_trylock(&lock) != 0) return;
    if (arc) {
        uint8_t ring[VARC_RINGS][VARC_LEDS];
        int intensity;
        vgrid_rings(arc, ring, &intensity);
        remote_arc(&ring[0][0], intensity, arc_turns);
    }
    pthread_mutex_unlock(&lock);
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

// under lock: plugged in or out as wanted (norns lets go of a device before it goes)
static void sync_grid(uint64_t now) {
    const bool wanted = grid_until[0] > now || grid_until[1] > now;
    if (!wanted && grid) {
        dev_list_remove(DEV_TYPE_MONOME, vgrid_path(grid));
        vgrid_close(grid);
        grid = NULL;
        remote_grid(0, 0, NULL, 0);
    } else if (wanted && !grid) {
        grid = vgrid_open("virtual grid", vgrid_sizes[grid_size][0], vgrid_sizes[grid_size][1], grid_changed, NULL);
        if (grid) dev_list_add(DEV_TYPE_MONOME, vgrid_path(grid), strdup("virtual grid"), NULL);
    }
}

static void sync_arc(uint64_t now) {
    const bool wanted = arc_until[0] > now || arc_until[1] > now;
    if (!wanted && arc) {
        for (int n = 0; n < VARC_RINGS; n++)
            if (arc_pushed & (1 << n)) vgrid_enc_key(arc, n, 0);
        arc_pushed = 0;
        dev_list_remove(DEV_TYPE_MONOME, vgrid_path(arc));
        vgrid_close(arc);
        arc = NULL;
        remote_arc(NULL, 0, NULL);
    } else if (wanted && !arc) {
        arc = vgrid_open_arc("monome arc virtual", VARC_RINGS, arc_changed, NULL);
        if (arc) dev_list_add(DEV_TYPE_MONOME, vgrid_path(arc), strdup("monome arc virtual"), NULL);
    }
}

static void control(int kind, int n, int value) {
    const uint64_t now = now_ms();
    bool grid_news = false, arc_news = false, crow_news = false;
    pthread_mutex_lock(&lock);
    switch (kind) {
    case SN_GRID_PLUG:
        if (n == 2) { // the size: a plugged grid is plugged again at it
            if (value < 1 || value > 3 || value == grid_size) break;
            grid_size = value;
            if (grid) {
                uint64_t keep[2] = {grid_until[0], grid_until[1]};
                grid_until[0] = grid_until[1] = 0;
                sync_grid(now);
                grid_until[0] = keep[0], grid_until[1] = keep[1];
            }
        } else if (n == 0 || n == 1) {
            grid_until[n] = value ? now + PLUG_LAPSE_MS : 0;
        }
        sync_grid(now);
        grid_news = true;
        break;
    case SN_GRID_KEY:
        if (grid) {
            const int x = n & 15, y = n >> 4;
            if (x < vgrid_sizes[grid_size][0] && y < vgrid_sizes[grid_size][1]) vgrid_key(grid, x, y, value != 0);
        }
        break;
    case SN_ARC_PLUG:
        if (n == 0 || n == 1) arc_until[n] = value ? now + PLUG_LAPSE_MS : 0;
        sync_arc(now);
        arc_news = true;
        break;
    case SN_ARC_ENC: // ticks, 1024 to the turn
        if (arc && n >= 0 && n < VARC_RINGS && value) {
            vgrid_enc(arc, n, value);
            arc_turns[n] += value / ARC_TICKS_PER_TURN;
            arc_news = true;
        }
        break;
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
    case SN_ARC_KEY:
        if (arc && n >= 0 && n < VARC_RINGS) {
            const int bit = 1 << n, down = value != 0;
            if (!!(arc_pushed & bit) != down) {
                arc_pushed ^= bit;
                vgrid_enc_key(arc, n, down);
            }
        }
        break;
    default:
        break;
    }
    pthread_mutex_unlock(&lock);
    if (grid_news) grid_changed(NULL); // published straight away
    if (arc_news) arc_changed(NULL);
    if (crow_news) crow_changed(NULL);
}

// a plug that is not said again lapses; the lights are published again (in case a change came
// while the lock was taken)
static void *lapse(void *) {
    pthread_setname_np(pthread_self(), "headless_devs");
    for (;;) {
        usleep(250000);
        pthread_mutex_lock(&lock);
        sync_grid(now_ms());
        sync_arc(now_ms());
        sync_crow(now_ms());
        pthread_mutex_unlock(&lock);
        grid_changed(NULL);
        arc_changed(NULL);
        crow_changed(NULL); // the crow says nothing while nothing moves: its block is written here too
    }
    return NULL;
}

extern "C" void headless_devices_start(void) {
#ifndef NORNS_ENGINE
    const char *headless = getenv("NORNS_HEADLESS");
    if (!headless || !strcmp(headless, "0")) return; // the window has its own
#endif
    remote_init(control);
    pthread_t t;
    pthread_create(&t, NULL, lapse, NULL);
    pthread_detach(t);
}
