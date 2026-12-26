/*
 * remote.c: see remote.h. Noodles' side of plugin/noodles_shm.h, and the controls the plugin
 * sends back by UDP (plugin/remote_protocol.h).
 */
#include "remote.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <unistd.h>

#include "../../../../plugin/noodles_shm.h"
#include "../../../../plugin/remote_protocol.h"

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER; // one writer at a time
static nshm_t *shm;
static int shm_fd = -1;
static char shm_file[600];
static pthread_t beat_thread;
static volatile int stopping;

// the newest screen: copied into the file at once while someone looks, else once a second
static uint32_t pixels[64][128];
static int pixels_pending;
static uint64_t pixels_at; // ms: the file's pixels were last brought up to date

static uint32_t reader_seen;
static uint64_t reader_moved_at;

static void (*on_control)(int kind, int n, int value);

static void head(nshm_head_t *h, uint32_t magic, uint32_t size) {
    h->magic = magic;
    h->version = 1;
    h->size = size;
    h->frame = 0;
}

// under lock: someone shows the screen
static int watched(uint64_t now) {
    uint32_t v = __atomic_load_n(&shm->header.reader, __ATOMIC_RELAXED);
    if (v != reader_seen) {
        reader_seen = v;
        reader_moved_at = now;
    }
    return reader_moved_at && now - reader_moved_at < NSHM_WATCH_MS;
}

// under lock: the newest screen into the file, the rows that changed
static void put_pixels(uint64_t now) {
    nshm_write_begin(shm);
    for (int y = 0; y < 64; y++) {
        if (memcmp(shm->screen.pixels[y], pixels[y], sizeof pixels[y]) != 0) {
            memcpy(shm->screen.pixels[y], pixels[y], sizeof pixels[y]);
        }
    }
    shm->screen.h.frame++;
    nshm_write_end(shm);
    pixels_pending = 0;
    pixels_at = now;
}

static void *beat(void *arg) {
    (void)arg;
    pthread_setname_np(pthread_self(), "noodles shm");
    uint64_t beat_at = 0;
    while (!stopping) {
        uint64_t now = nshm_now_ms();
        pthread_mutex_lock(&lock);
        if (shm) {
            if (now - beat_at >= NSHM_HEARTBEAT_MS) {
                __atomic_store_n(&shm->header.heartbeat_ms, now, __ATOMIC_RELEASE);
                beat_at = now;
            }
            // a screen held back while nobody looked: now someone does, or a second is up
            if (pixels_pending && (watched(now) || now - pixels_at >= 1000)) put_pixels(now);
        }
        pthread_mutex_unlock(&lock);
        usleep(20000);
    }
    return NULL;
}

// the file of this instance. another Noodles of the same instance holds its lock: none here.
// a file left from one that stopped is replaced, so that readers see a new file
static int open_file(void) {
    int instance = nshm_instance();
    if (!nshm_path(shm_file, sizeof shm_file, instance, 1)) {
        fprintf(stderr, "remote: no directory for the shared memory\n");
        return -1;
    }
    int old = open(shm_file, O_RDWR | O_CLOEXEC);
    if (old >= 0) {
        if (flock(old, LOCK_EX | LOCK_NB) != 0) {
            fprintf(stderr, "remote: Noodles %d runs already (%s)\n", instance, shm_file);
            close(old);
            return -1;
        }
        unlink(shm_file);
        close(old);
    }
    int fd = open(shm_file, O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    if (fd < 0 || flock(fd, LOCK_EX | LOCK_NB) != 0 || ftruncate(fd, sizeof(nshm_t)) != 0) {
        fprintf(stderr, "remote: cannot make %s: %s\n", shm_file, strerror(errno));
        if (fd >= 0) close(fd);
        return -1;
    }
    void *m = mmap(NULL, sizeof(nshm_t), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (m == MAP_FAILED) {
        close(fd);
        return -1;
    }
    nshm_t *s = (nshm_t *)m;
    memset(s, 0, sizeof *s);
    head(&s->screen.h, NSHM_SCREEN_MAGIC, sizeof s->screen);
    head(&s->grid.h, NSHM_GRID_MAGIC, sizeof s->grid);
    head(&s->arc.h, NSHM_ARC_MAGIC, sizeof s->arc);
    head(&s->follow.h, NSHM_FOLLOW_MAGIC, sizeof s->follow);
    head(&s->home.h, NSHM_HOME_MAGIC, sizeof s->home);
    head(&s->params.h, NSHM_PARAMS_MAGIC, sizeof s->params);
    head(&s->prmv.h, NSHM_PRMV_MAGIC, sizeof s->prmv);
    head(&s->script.h, NSHM_SCRIPT_MAGIC, sizeof s->script);
    head(&s->dlist.h, NSHM_DLIST_MAGIC, sizeof s->dlist);
    head(&s->crow.h, NSHM_CROW_MAGIC, sizeof s->crow);
    const char *home = getenv("HOME");
    if (home) snprintf(s->home.path, sizeof s->home.path, "%s", home);
    s->header.version = NSHM_VERSION;
    s->header.size = sizeof *s;
    s->header.features =
        NSHM_F_SCREEN | NSHM_F_GRID | NSHM_F_ARC | NSHM_F_FOLLOW | NSHM_F_HOME | NSHM_F_PARAMS | NSHM_F_PRMV | NSHM_F_SCRIPT | NSHM_F_DLIST | NSHM_F_CROW;
    s->header.instance = (uint32_t)instance;
    s->header.instance_id = (uint32_t)(nshm_now_ms() * 2654435761u) ^ (uint32_t)getpid();
    s->header.heartbeat_ms = nshm_now_ms();
    s->header.pid = (uint32_t)getpid();
    // the magic last: a reader takes the file for one once it is complete
    __atomic_store_n(&s->header.magic, NSHM_MAGIC, __ATOMIC_RELEASE);
    shm = s;
    shm_fd = fd; // kept open: it holds the lock
    return 0;
}

int remote_open(void) {
    pthread_mutex_lock(&lock);
    int ok = shm != NULL;
    if (!ok && open_file() == 0) {
        ok = 1;
        stopping = 0;
        pthread_create(&beat_thread, NULL, beat, NULL);
    }
    pthread_mutex_unlock(&lock);
    return ok ? 0 : -1;
}

void remote_close(void) {
    pthread_mutex_lock(&lock);
    nshm_t *s = shm;
    shm = NULL;
    stopping = 1;
    pthread_mutex_unlock(&lock);
    if (!s) return;
    pthread_join(beat_thread, NULL);
    __atomic_store_n(&s->header.ready, NSHM_STARTING, __ATOMIC_RELEASE);
    __atomic_store_n(&s->header.pid, 0, __ATOMIC_RELEASE); // readers that keep it mapped: gone
    unlink(shm_file);
    munmap(s, sizeof *s);
    close(shm_fd);
    shm_fd = -1;
}

//--- the controls, by UDP

static void *listen_thread(void *arg) {
    int s = (int)(intptr_t)arg;
    pthread_setname_np(pthread_self(), "noodles remote");
    for (;;) {
        sn_control_t c;
        ssize_t got = recv(s, &c, sizeof c, 0);
        if (got == (ssize_t)sizeof c && c.kind >= SN_KEY && c.kind <= SN_CROW_IN && c.kind != SN_FOLLOWED) {
            if ((c.kind == SN_KEY || c.kind == SN_ENC || c.kind == SN_NUDGE) && (c.n < 1 || c.n > 3)) continue;
            on_control(c.kind, c.n, c.value);
        }
    }
    return NULL;
}

int remote_port(void) {
    return SN_REMOTE_PORT + 10 * nshm_instance();
}

void remote_init(void (*control)(int kind, int n, int value)) {
    remote_open();
    if (!control) return;
    on_control = control;
    int s = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof addr);
    addr.sin_family = AF_INET;
    addr.sin_port = htons((uint16_t)remote_port());
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (s < 0 || bind(s, (struct sockaddr *)&addr, sizeof addr) != 0) {
        fprintf(stderr, "remote: the plugin's controls cannot reach norns (port %d in use)\n", remote_port());
        if (s >= 0) close(s);
        return;
    }
    pthread_t t;
    pthread_create(&t, NULL, listen_thread, (void *)(intptr_t)s);
    pthread_detach(t);
}

//--- what is shown

void remote_state(const void *state, int size, int style) {
    pthread_mutex_lock(&lock);
    if (shm && size >= 0 && size <= (int)sizeof shm->screen.state &&
        (shm->screen.style != style || memcmp(shm->screen.state, state, (size_t)size) != 0)) {
        nshm_write_begin(shm);
        shm->screen.style = style;
        memcpy(shm->screen.state, state, (size_t)size);
        shm->screen.h.frame++;
        nshm_write_end(shm);
    }
    pthread_mutex_unlock(&lock);
}

void remote_frame(const unsigned char *data, int stride) {
    pthread_mutex_lock(&lock);
    if (shm) {
        int changed = 0;
        for (int y = 0; y < 64; y++) {
            const void *row = data + (size_t)y * (size_t)stride;
            if (memcmp(pixels[y], row, sizeof pixels[y]) != 0) {
                memcpy(pixels[y], row, sizeof pixels[y]);
                changed = 1;
            }
        }
        if (changed) {
            uint64_t now = nshm_now_ms();
            pixels_pending = 1;
            if (watched(now) || now - pixels_at >= 1000) put_pixels(now);
        }
    }
    pthread_mutex_unlock(&lock);
}

// the grid and arc are published again and again (headless_devices.cc, 4 times a second, and on
// each change): the block and its frame move only when something changed, so readers don't draw
// the same picture again
void remote_grid(int cols, int rows, const unsigned char *level, int intensity) {
    static const unsigned char none[sizeof shm->grid.level] = {0};
    pthread_mutex_lock(&lock);
    if (shm && shm->grid.cols == cols && shm->grid.rows == rows && shm->grid.intensity == intensity &&
        !memcmp(shm->grid.level, level ? level : none, sizeof shm->grid.level)) {
        pthread_mutex_unlock(&lock);
        return;
    }
    if (shm) {
        nshm_write_begin(shm);
        shm->grid.cols = cols;
        shm->grid.rows = rows;
        shm->grid.intensity = intensity;
        if (level) memcpy(shm->grid.level, level, sizeof shm->grid.level);
        else memset(shm->grid.level, 0, sizeof shm->grid.level);
        shm->grid.h.frame++;
        nshm_write_end(shm);
    }
    pthread_mutex_unlock(&lock);
}

void remote_arc(const unsigned char *level, int intensity, const double *turns) {
    static const unsigned char none[sizeof shm->arc.level] = {0};
    pthread_mutex_lock(&lock);
    if (shm && shm->arc.plugged == (level != NULL) && shm->arc.intensity == intensity &&
        !memcmp(shm->arc.level, level ? level : none, sizeof shm->arc.level)) {
        int same = 1;
        for (int n = 0; turns && n < 4; n++) same = same && shm->arc.turn[n] == (float)turns[n];
        if (same) {
            pthread_mutex_unlock(&lock);
            return;
        }
    }
    if (shm) {
        nshm_write_begin(shm);
        shm->arc.plugged = level != NULL;
        shm->arc.intensity = intensity;
        if (level) memcpy(shm->arc.level, level, sizeof shm->arc.level);
        else memset(shm->arc.level, 0, sizeof shm->arc.level);
        for (int n = 0; turns && n < 4; n++) shm->arc.turn[n] = (float)turns[n];
        shm->arc.h.frame++;
        nshm_write_end(shm);
    }
    pthread_mutex_unlock(&lock);
}

void remote_follow(int i, int value) {
    pthread_mutex_lock(&lock);
    if (shm && i >= 0 && i < NSHM_FOLLOWS) {
        nshm_write_begin(shm);
        shm->follow.value[i] = (uint16_t)value;
        shm->follow.seq[i]++;
        shm->follow.h.frame++;
        nshm_write_end(shm);
    }
    pthread_mutex_unlock(&lock);
}

void remote_params(const char *text, size_t length) {
    pthread_mutex_lock(&lock);
    if (shm) {
        if (length > sizeof shm->params.text) length = sizeof shm->params.text;
        if (length != shm->params.length || memcmp(shm->params.text, text, length) != 0) {
            nshm_write_begin(shm);
            memcpy(shm->params.text, text, length);
            shm->params.length = (uint32_t)length;
            shm->params.h.frame++;
            nshm_write_end(shm);
        }
    }
    pthread_mutex_unlock(&lock);
}

void remote_prmv_layout(const char *text, size_t length, int count) {
    pthread_mutex_lock(&lock);
    if (shm) {
        if (length > sizeof shm->prmv.layout) length = sizeof shm->prmv.layout;
        if (count > NSHM_PRMV_MAX) count = NSHM_PRMV_MAX;
        if (count < 0) count = 0;
        nshm_write_begin(shm);
        memcpy(shm->prmv.layout, text, length);
        shm->prmv.layout_length = (uint32_t)length;
        shm->prmv.count = (uint32_t)count;
        shm->prmv.layout_frame++;
        shm->prmv.h.frame++;
        nshm_write_end(shm);
    }
    pthread_mutex_unlock(&lock);
}

void remote_prmv_value(int record, double value, const char *text) {
    pthread_mutex_lock(&lock);
    if (shm && record >= 0 && record < NSHM_PRMV_MAX) {
        nshm_prmv_value_t *v = &shm->prmv.values[record];
        char t[sizeof v->text];
        snprintf(t, sizeof t, "%s", text ? text : "");
        if (v->value != value || strcmp(v->text, t) != 0) {
            nshm_write_begin(shm);
            v->value = value;
            memcpy(v->text, t, sizeof t);
            v->gen++;
            shm->prmv.values_frame++;
            shm->prmv.h.frame++;
            nshm_write_end(shm);
        }
    }
    pthread_mutex_unlock(&lock);
}

void remote_ready(int ready) {
    pthread_mutex_lock(&lock);
    if (shm) __atomic_store_n(&shm->header.ready, (uint32_t)ready, __ATOMIC_RELEASE);
    pthread_mutex_unlock(&lock);
}

void remote_script(int state, const char *path, const char *real_path) {
    pthread_mutex_lock(&lock);
    if (shm) {
        nshm_write_begin(shm);
        shm->script.state = (uint32_t)state;
        snprintf(shm->script.path, sizeof shm->script.path, "%s", path ? path : "");
        snprintf(shm->script.real_path, sizeof shm->script.real_path, "%s", real_path ? real_path : "");
        shm->script.h.frame++;
        nshm_write_end(shm);
    }
    pthread_mutex_unlock(&lock);
}

void remote_dlist(const void *data, size_t length) {
    pthread_mutex_lock(&lock);
    if (shm && length <= NSHM_DLIST_BYTES) {
        nshm_dlist_t *d = &shm->dlist;
        uint32_t other = (d->which & 1u) ^ 1u;
        memcpy(d->buf[other], data, length); // readers copy the other buffer meanwhile
        uint32_t gen = d->generation[d->which & 1u] + 1;
        uint32_t s = __atomic_load_n(&d->seq, __ATOMIC_RELAXED);
        __atomic_store_n(&d->seq, s | 1u, __ATOMIC_RELAXED);
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
        d->length[other] = (uint32_t)length;
        d->generation[other] = gen;
        d->which = other;
        d->h.frame++;
        __atomic_store_n(&d->seq, (s | 1u) + 1u, __ATOMIC_RELEASE);
    }
    pthread_mutex_unlock(&lock);
}

void remote_crow(int plugged, const double in[2], const double out[4], const char mode[2][32],
                 const float scope_min[6][160], const float scope_max[6][160]) {
    pthread_mutex_lock(&lock);
    if (shm) {
        nshm_crow_t *c = &shm->crow;
        nshm_write_begin(shm);
        c->plugged = plugged;
        for (int i = 0; i < 2; i++) c->in[i] = plugged ? (float)in[i] : 0;
        for (int i = 0; i < 4; i++) c->out[i] = plugged ? (float)out[i] : 0;
        if (plugged) {
            memcpy(c->mode, mode, sizeof c->mode);
            memcpy(c->scope_min, scope_min, sizeof c->scope_min);
            memcpy(c->scope_max, scope_max, sizeof c->scope_max);
        } else {
            memset(c->mode, 0, sizeof c->mode);
            memset(c->scope_min, 0, sizeof c->scope_min);
            memset(c->scope_max, 0, sizeof c->scope_max);
        }
        c->h.frame++;
        nshm_write_end(shm);
    }
    pthread_mutex_unlock(&lock);
}
