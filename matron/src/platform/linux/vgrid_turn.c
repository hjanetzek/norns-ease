/*
 * vgrid_turn.c: see vgrid_turn.h
 */
#include <pthread.h>
#include <string.h>

#include "vgrid_turn.h"

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static int turn;
static void (*on_change)(void *ctx);
static void *on_change_ctx;

void vgrid_set_rotation(int rotation) {
    pthread_mutex_lock(&lock);
    turn = rotation & 3;
    void (*f)(void *) = on_change;
    void *ctx = on_change_ctx;
    pthread_mutex_unlock(&lock);
    if (f) f(ctx);
}

int vgrid_rotation(void) {
    pthread_mutex_lock(&lock);
    int r = turn;
    pthread_mutex_unlock(&lock);
    return r;
}

void vgrid_rotation_listen(void (*changed)(void *ctx), void *ctx) {
    pthread_mutex_lock(&lock);
    on_change = changed;
    on_change_ctx = ctx;
    pthread_mutex_unlock(&lock);
}

// as libmonome's rotation.c sends to the device
void vgrid_turned(int rotation, int cols, int rows, int x, int y, int *px, int *py) {
    switch (rotation & 3) {
    case 1: *px = y; *py = rows - 1 - x; break;
    case 2: *px = cols - 1 - x; *py = rows - 1 - y; break;
    case 3: *px = cols - 1 - y; *py = x; break;
    default: *px = x; *py = y; break;
    }
}

int vgrid_is_virtual(const char *path) {
    const char *name = strrchr(path, '/');
    if (!name || !strstr(path, "/nornsgrid")) return 0;
    name++;
    return !strncmp(name, "grid-", 5) ? 1 : !strncmp(name, "arc-", 4) ? 2 : 0;
}
