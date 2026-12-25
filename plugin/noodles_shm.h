/*
 * noodles_shm.h: what a running Noodles shows of itself, for the DAW plugin, the VCV module and
 * the Electra One: one file per Noodles instance, mapped by both sides on one computer.
 *
 *   $NOODLES_SHM_DIR/<instance>.shm, the directory by default $XDG_RUNTIME_DIR/noodles
 *   (else /tmp/noodles-<uid>), mode 0700, the file 0600. <instance> is NORNS_INSTANCE, 0 if unset.
 *
 * written by matron (platform/linux/remote.c), read here (nshm_reader_*). native byte order: one
 * computer. the design follows fm1player's screen file (zynthian-fm1player, device-panel):
 *
 * - seq (header) is odd while Noodles writes. a reader copies what it needs and keeps the copy only
 *   if seq was even and the same before and after (nshm_read): no half-written frames.
 * - each block starts with magic, version, size and frame; frame moves with every change of the
 *   block, so a reader copies a block only when it changed. features says which blocks there are;
 *   a newer Noodles may add blocks at the end, and a reader of version 1 keeps working.
 * - reader: a reader that shows the screen changes this word at least once a second
 *   (nshm_reader_show). the pixels are copied into the file at the screen's rate only while it
 *   moved within NSHM_WATCH_MS, else once a second: nobody looks.
 * - pid and heartbeat (CLOCK_MONOTONIC ms, renewed every NSHM_HEARTBEAT_MS) say Noodles runs;
 *   instance_id is new at every start, so a reader lets go of what it latched (held keys).
 *   ready says when norns has finished starting (SuperCollider up, the last script resumed):
 *   load a script only then. SYSTEM > RESTART makes a new file (new instance_id)
 * - controls go the other way by UDP (remote_protocol.h), on port SN_REMOTE_PORT + 10 * instance.
 */
#pragma once

#include "norns_instance.h"
#include <errno.h>
#include <fcntl.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sched.h>
#include <time.h>
#include <unistd.h>

#ifdef __cplusplus
extern "C" {
#endif

#define NSHM_MAGIC 0x314c444eu // "NDL1"
#define NSHM_VERSION 1u
#define NSHM_HEARTBEAT_MS 250u
#define NSHM_ALIVE_MS 2000u // no heartbeat for this long: Noodles is gone (or hangs)
#define NSHM_WATCH_MS 2000u // the reader word moved this recently: someone shows the screen

// the blocks (header.features bits, and each block's magic)
#define NSHM_F_SCREEN (1u << 0)
#define NSHM_F_GRID (1u << 1)
#define NSHM_F_ARC (1u << 2)
#define NSHM_F_FOLLOW (1u << 3)
#define NSHM_F_HOME (1u << 4)
#define NSHM_F_PARAMS (1u << 5)
#define NSHM_F_PRMV (1u << 6)
#define NSHM_F_SCRIPT (1u << 7)
#define NSHM_F_DLIST (1u << 8)
#define NSHM_F_CROW (1u << 9)

// header.ready
enum { NSHM_STARTING = 0, NSHM_READY = 1, NSHM_FAILED = 2 };
#define NSHM_SCREEN_MAGIC 0x4e524353u // "SCRN"
#define NSHM_GRID_MAGIC 0x44495247u   // "GRID"
#define NSHM_ARC_MAGIC 0x20435241u    // "ARC "
#define NSHM_FOLLOW_MAGIC 0x4c4c4f46u // "FOLL"
#define NSHM_HOME_MAGIC 0x454d4f48u   // "HOME"
#define NSHM_PARAMS_MAGIC 0x4d524150u // "PARM"
#define NSHM_PRMV_MAGIC 0x564d5250u   // "PRMV"
#define NSHM_SCRIPT_MAGIC 0x50524353u // "SCRP"
#define NSHM_DLIST_MAGIC 0x54534c44u  // "DLST"
#define NSHM_CROW_MAGIC 0x574f5243u   // "CROW"

typedef struct {
    uint32_t magic, version, size; // the block's
    uint32_t frame;                // moves with every change of the block
} nshm_head_t;

typedef struct {
    uint32_t magic;        // NSHM_MAGIC
    uint32_t version;      // NSHM_VERSION
    uint32_t seq;          // odd while Noodles writes
    uint32_t size;         // of the whole file
    uint32_t features;     // NSHM_F_*: the blocks there are
    uint32_t reader;       // readers change it while they show the screen
    uint32_t instance;     // NORNS_INSTANCE
    uint32_t instance_id;  // new at every start of Noodles
    uint32_t pid;          // 0 once Noodles has stopped
    uint32_t ready;        // NSHM_STARTING, NSHM_READY (startup done), NSHM_FAILED (it timed out)
    uint64_t heartbeat_ms; // CLOCK_MONOTONIC
    uint32_t reserved[4];
} nshm_header_t;

// the norns screen and the state of the window around it
typedef struct {
    nshm_head_t h;
    int32_t style;            // SKIN_STYLE_*
    uint32_t reserved;
    uint8_t state[256];       // the window's skin_state_t (device_skin.h), its toast left out
    uint32_t pixels[64][128]; // 0xXXrrggbb (cairo RGB24 / ARGB32 rows): the top byte means nothing
} nshm_screen_t;

// the virtual grid's lights, as the device has them (not turned)
typedef struct {
    nshm_head_t h;
    int32_t cols, rows;    // 0: no grid is plugged in
    int32_t intensity;     // 0-15
    uint32_t reserved;
    uint8_t level[16][16]; // [y][x], 0-15
} nshm_grid_t;

// the virtual arc's rings
typedef struct {
    nshm_head_t h;
    int32_t plugged;      // 0: no arc is plugged in
    int32_t intensity;    // 0-15
    uint8_t level[4][64]; // [ring][led], 0-15, led 0 at the top, clockwise
    float turn[4];        // where each knob's dot is, in turns: the same in every view
} nshm_arc_t;

// what a mod's controller (the Electra One) has moved, for the knobs and X/Y pads elsewhere to go
// along. 0-15: CC knobs 1-16, 16 X, 17 Y (values 0-16383), 18-23 the amounts of X/Y slots 1-6 (0-100)
#define NSHM_FOLLOWS 24
typedef struct {
    nshm_head_t h;
    uint32_t seq[NSHM_FOLLOWS]; // counts up with every move
    uint16_t value[NSHM_FOLLOWS];
} nshm_follow_t;

// the running norns' home folder (UTF-8), for files dropped on the plugin
typedef struct {
    nshm_head_t h;
    char path[1024];
} nshm_home_t;

// the loaded script's parameters for the knobs, in the lines of dust/data/noodles_params.txt
// (plugin/knob_params.h): lua/core/menu.lua writes both
#define NSHM_PARAMS_TEXT 65536
typedef struct {
    nshm_head_t h;
    uint32_t length; // of text, without a terminating 0
    uint32_t reserved;
    char text[NSHM_PARAMS_TEXT];
} nshm_params_t;

// the script's parameters with their ranges and values, for a host's own controllers (zynthian):
// added to version 1 after the blocks above (NSHM_F_PRMV says it is there).
// layout: one line per parameter, record i = line i, fields split by tabs (names and labels have
// no tab, newline or \x1f in them):
//   index  id  name  group  type  min  max  default  step  options  owner
// index: params' own (1-); id: what params:set and OSC /param/<id> take; group: the separator or
// group it sits under; type: number option control taper binary trigger file text; min, max,
// default, step: numbers (empty where they mean nothing; min/max can be -inf/inf, as norns' dB
// controls have them); options: an option's labels, split by \x1f; owner: "script" or "system"
// (norns' own: levels, reverb, clock...).
// layout_frame moves when the layout changed (a script loaded, parameters added), values_frame
// when any value did, a record's gen when its value did
#define NSHM_PRMV_MAX 1024
#define NSHM_PRMV_LAYOUT 131072
typedef struct {
    uint32_t gen;  // moves when this value changed
    uint32_t pad;
    double value;  // the raw number params:set takes (an option: its number, 1-); 0 for trigger, file, text
    char text[32]; // params:string(), cut to fit
} nshm_prmv_value_t;
typedef struct {
    nshm_head_t h;          // its frame moves with either part
    uint32_t layout_frame;
    uint32_t values_frame;
    uint32_t count;         // the records (lines) there are
    uint32_t layout_length; // of layout, without a terminating 0
    char layout[NSHM_PRMV_LAYOUT];
    nshm_prmv_value_t values[NSHM_PRMV_MAX];
} nshm_prmv_t;

// the script norns runs (features NSHM_F_SCRIPT, after PRMV). frame moves with every load, clear
// and change of state
enum { NSHM_SCRIPT_NONE = 0, NSHM_SCRIPT_LOADING = 1, NSHM_SCRIPT_RUNNING = 2, NSHM_SCRIPT_ERROR = 3 };
typedef struct {
    nshm_head_t h;
    uint32_t state;      // NSHM_SCRIPT_*: loading until its init has run (after its engine loaded)
    uint32_t reserved;
    char path[512];      // as norns names it: /home/we/dust/code/<name>/<name>.lua; "" for none
    char real_path[512]; // the same file in the norns home
} nshm_script_t;

// the screen as a display list (linux/display-list.md), double-buffered with a sequence word of its
// own (features NSHM_F_DLIST, after SCRIPT): the writer fills buf[!which], then flips which
// between two increments of seq. a reader reads seq (even), which and length[which], copies
// buf[which], and keeps the copy if seq has not moved. a frame at every screen.update()
#define NSHM_DLIST_BYTES 131072
typedef struct {
    nshm_head_t h;          // frame: moves with every frame
    uint32_t seq;
    uint32_t which;         // the newest frame's buffer, 0 or 1
    uint32_t length[2];     // bytes of each buffer's frame
    uint32_t generation[2]; // each buffer's frame number (counts up)
    uint32_t reserved[2];
    uint8_t buf[2][NSHM_DLIST_BYTES];
} nshm_dlist_t;

// the virtual crow (features NSHM_F_CROW, after DLIST): what the window's crow pane shows
#define NSHM_CROW_SCOPE 160 // the last 2 s in bins of 12.5 ms
typedef struct {
    nshm_head_t h;                // frame: moves with every change
    int32_t plugged;              // 0: no virtual crow
    uint32_t reserved;
    float in[2];                  // the inputs' voltages
    float out[4];                 // the outputs'
    char mode[2][32];             // what each input does ("stream 0.10", "change rising"...)
    float scope_min[6][NSHM_CROW_SCOPE]; // inputs 1-2, outputs 1-4: each bin's lowest voltage,
    float scope_max[6][NSHM_CROW_SCOPE]; // and its highest, oldest first
} nshm_crow_t;

typedef struct {
    nshm_header_t header;
    nshm_screen_t screen;
    nshm_grid_t grid;
    nshm_arc_t arc;
    nshm_follow_t follow;
    nshm_home_t home;
    nshm_params_t params;
    nshm_prmv_t prmv;     // (added: the blocks before it keep their places)
    nshm_script_t script; // (added after prmv)
    nshm_dlist_t dlist;   // (added after script)
    nshm_crow_t crow;     // (added after dlist)
} nshm_t;

// the layout of version 1: a change here is a new version
#ifdef __cplusplus
static_assert(sizeof(nshm_header_t) == 64, "header");
static_assert(offsetof(nshm_t, screen) == 64 && sizeof(nshm_screen_t) == 33048, "screen block");
static_assert(offsetof(nshm_t, prmv) == 100456 && sizeof(nshm_prmv_value_t) == 48, "version 1, then prmv");
static_assert(offsetof(nshm_t, script) == 280712 && offsetof(nshm_t, header.ready) == 36, "prmv, then script");
static_assert(offsetof(nshm_t, dlist) == 281760 && sizeof(nshm_dlist_t) == 262192, "script, then dlist");
static_assert(offsetof(nshm_t, crow) == 543952 && sizeof(nshm_crow_t) == 7792, "dlist, then crow");
static_assert(sizeof(nshm_t) == 551744, "file");
#else
_Static_assert(sizeof(nshm_header_t) == 64, "header");
_Static_assert(offsetof(nshm_t, screen) == 64 && sizeof(nshm_screen_t) == 33048, "screen block");
_Static_assert(offsetof(nshm_t, prmv) == 100456 && sizeof(nshm_prmv_value_t) == 48, "version 1, then prmv");
_Static_assert(offsetof(nshm_t, script) == 280712 && offsetof(nshm_t, header.ready) == 36, "prmv, then script");
_Static_assert(offsetof(nshm_t, dlist) == 281760 && sizeof(nshm_dlist_t) == 262192, "script, then dlist");
_Static_assert(offsetof(nshm_t, crow) == 543952 && sizeof(nshm_crow_t) == 7792, "dlist, then crow");
_Static_assert(sizeof(nshm_t) == 551744, "file");
#endif

static inline uint64_t nshm_now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000u + (uint64_t)t.tv_nsec / 1000000u;
}

static inline int nshm_instance(void) {
    return norns_instance(); // norns_instance.h: NORNS_INSTANCE
}

// the directory of the files; created (0700) when create is set. 0 if it has no room in out
static inline int nshm_dir(char *out, size_t size, int create) {
    const char *dir = getenv("NOODLES_SHM_DIR");
    const char *run = getenv("XDG_RUNTIME_DIR");
    int n;
    if (dir && *dir) n = snprintf(out, size, "%s", dir);
    else if (run && *run) n = snprintf(out, size, "%s/noodles", run);
    else n = snprintf(out, size, "/tmp/noodles-%u", (unsigned)getuid());
    if (n <= 0 || (size_t)n >= size) return 0;
    if (create && mkdir(out, 0700) != 0 && errno != EEXIST) return 0;
    return 1;
}

static inline int nshm_path(char *out, size_t size, int instance, int create) {
    char dir[512];
    if (!nshm_dir(dir, sizeof dir, create)) return 0;
    int n = snprintf(out, size, "%s/%d.shm", dir, instance);
    return n > 0 && (size_t)n < size;
}

//--- the seqlock

static inline uint32_t nshm_seq_load(const nshm_t *m) {
    return __atomic_load_n(&m->header.seq, __ATOMIC_ACQUIRE);
}

// writer only (one at a time: remote.c serialises its writers)
static inline void nshm_write_begin(nshm_t *m) {
    uint32_t s = __atomic_load_n(&m->header.seq, __ATOMIC_RELAXED);
    __atomic_store_n(&m->header.seq, s | 1u, __ATOMIC_RELAXED);
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
}

static inline void nshm_write_end(nshm_t *m) {
    uint32_t s = __atomic_load_n(&m->header.seq, __ATOMIC_RELAXED);
    __atomic_store_n(&m->header.seq, (s | 1u) + 1u, __ATOMIC_RELEASE);
}

//--- reading

typedef struct {
    nshm_t *map;
    int instance;
    dev_t dev;
    ino_t ino;
    uint32_t instance_id; // of the Noodles mapped
    uint32_t shown;       // the value last put in the reader word
    uint64_t checked_ms;  // when the file was last looked for
} nshm_reader_t;

static inline void nshm_reader_init(nshm_reader_t *r, int instance) {
    memset(r, 0, sizeof *r);
    r->instance = instance;
}

static inline void nshm_reader_close(nshm_reader_t *r) {
    if (r->map) munmap(r->map, sizeof(nshm_t));
    r->map = NULL;
}

// the header as Noodles wrote it, and whether that Noodles runs
static inline int nshm_reader_alive(const nshm_reader_t *r) {
    if (!r->map) return 0;
    const nshm_header_t *h = &r->map->header;
    uint64_t beat = __atomic_load_n(&h->heartbeat_ms, __ATOMIC_ACQUIRE);
    return h->magic == NSHM_MAGIC && h->version == NSHM_VERSION &&
           __atomic_load_n(&h->pid, __ATOMIC_ACQUIRE) != 0 && nshm_now_ms() - beat < NSHM_ALIVE_MS;
}

// (re)maps the file of a running Noodles; call it before each look (cheap: the file is looked
// for at most every 500 ms). 1: a running Noodles is mapped. *restarted: it is not the one of
// the last call (also when there was none): drop what was latched
static inline int nshm_reader_attach(nshm_reader_t *r, int *restarted) {
    if (restarted) *restarted = 0;
    uint64_t now = nshm_now_ms();
    if (r->checked_ms && now - r->checked_ms < 500) return nshm_reader_alive(r);
    r->checked_ms = now;
    char path[600];
    struct stat st;
    if (!nshm_path(path, sizeof path, r->instance, 0) || stat(path, &st) != 0) {
        nshm_reader_close(r);
        return 0;
    }
    if (!r->map || st.st_dev != r->dev || st.st_ino != r->ino) { // a new file: a new start
        nshm_reader_close(r);
        if (st.st_size < (off_t)sizeof(nshm_t)) return 0;
        int fd = open(path, O_RDWR | O_CLOEXEC); // read-write for the reader word only
        if (fd < 0) return 0;
        void *m = mmap(NULL, sizeof(nshm_t), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        close(fd);
        if (m == MAP_FAILED) return 0;
        r->map = (nshm_t *)m;
        r->dev = st.st_dev;
        r->ino = st.st_ino;
    }
    if (!nshm_reader_alive(r)) return 0;
    uint32_t id = __atomic_load_n(&r->map->header.instance_id, __ATOMIC_ACQUIRE);
    if (id != r->instance_id) {
        r->instance_id = id;
        if (restarted) *restarted = 1;
    }
    return 1;
}

// a block's frame, to see whether it changed (not consistent with anything: nshm_read is)
static inline uint32_t nshm_frame(const nshm_reader_t *r, const nshm_head_t *block_in_map) {
    (void)r;
    return __atomic_load_n(&block_in_map->frame, __ATOMIC_ACQUIRE);
}

// a consistent copy of size bytes at offset (offsetof(nshm_t, ...)). 1: copied
static inline int nshm_read(const nshm_reader_t *r, size_t offset, size_t size, void *out) {
    if (!r->map || offset + size > sizeof(nshm_t)) return 0;
    for (int tries = 0; tries < 1000; tries++) {
        uint32_t s1 = nshm_seq_load(r->map);
        if (s1 & 1u) {
            sched_yield();
            continue;
        }
        memcpy(out, (const char *)r->map + offset, size);
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        if (__atomic_load_n(&r->map->header.seq, __ATOMIC_RELAXED) == s1) return 1;
    }
    return 0;
}

#define NSHM_READ(r, member, out) nshm_read((r), offsetof(nshm_t, member), sizeof((out)), &(out))

// the newest display list into out (cap bytes): its length, 0 if there is none or it did not fit;
// *generation its frame number
static inline size_t nshm_read_dlist(const nshm_reader_t *r, void *out, size_t cap, uint32_t *generation) {
    if (!r->map || !(r->map->header.features & NSHM_F_DLIST)) return 0;
    const nshm_dlist_t *d = &r->map->dlist;
    for (int tries = 0; tries < 1000; tries++) {
        uint32_t s1 = __atomic_load_n(&d->seq, __ATOMIC_ACQUIRE);
        if (s1 & 1u) {
            sched_yield();
            continue;
        }
        uint32_t w = d->which & 1u, len = d->length[w], gen = d->generation[w];
        if (len > NSHM_DLIST_BYTES || len > cap) return 0;
        memcpy(out, d->buf[w], len);
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        if (__atomic_load_n(&d->seq, __ATOMIC_RELAXED) == s1) {
            if (generation) *generation = gen;
            return len;
        }
    }
    return 0;
}

// this reader shows the screen: call it at least once a second while it does
static inline void nshm_reader_show(nshm_reader_t *r) {
    if (!r->map) return;
    uint64_t now = nshm_now_ms();
    uint32_t v = (uint32_t)(now / 250u) ^ (uint32_t)getpid() << 16;
    if (v == r->shown) return;
    r->shown = v;
    __atomic_store_n(&r->map->header.reader, v, __ATOMIC_RELAXED);
}

#ifdef __cplusplus
}
#endif
