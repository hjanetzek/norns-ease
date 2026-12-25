/*
 * screen:shm: norns' screen with no window, published to the shared memory only
 * (platform/linux/remote.c, plugin/noodles_shm.h): for norns run headless (NORNS_HEADLESS=1),
 * where something else shows the screen (a zynthian widget, the DAW plugin)
 */
#include <cairo.h>
#include <pthread.h>
#include <stdio.h>

#include "hardware/io.h"
#include "hardware/screen/screens.h"
#include "platform/linux/remote.h"

static int screen_shm_config(matron_io_t *io, lua_State *l);
static int screen_shm_setup(matron_io_t *io);
static void screen_shm_destroy(matron_io_t *io);
static void screen_shm_paint(matron_fb_t *fb);
static void screen_shm_bind(matron_fb_t *fb, cairo_surface_t *surface);

static pthread_mutex_t paint_lock = PTHREAD_MUTEX_INITIALIZER;
static bool closed = false;
static cairo_surface_t *source; // matron's picture (ARGB32), as bound

screen_ops_t screen_shm_ops = {
    .io_ops.name = "screen:shm",
    .io_ops.type = IO_SCREEN,
    .io_ops.data_size = sizeof(int), // (none needed; io.cc allocates it)
    .io_ops.config = screen_shm_config,
    .io_ops.setup = screen_shm_setup,
    .io_ops.destroy = screen_shm_destroy,

    .paint = screen_shm_paint,
    .bind = screen_shm_bind,
};

int screen_shm_config(matron_io_t *io, lua_State *l) {
    (void)io;
    (void)l;
    return 0;
}

int screen_shm_setup(matron_io_t *io) {
    matron_fb_t *fb = (matron_fb_t *)io;
    // what matron paints onto: a picture of its own, the source's copy
    fb->surface = cairo_image_surface_create(CAIRO_FORMAT_RGB24, 128, 64);
    fb->cairo = cairo_create(fb->surface);
    return 0;
}

static void screen_shm_destroy(matron_io_t *io) {
    matron_fb_t *fb = (matron_fb_t *)io;
    pthread_mutex_lock(&paint_lock);
    closed = true;
    pthread_mutex_unlock(&paint_lock);
    cairo_destroy(fb->cairo);
    cairo_surface_destroy(fb->surface);
}

static void screen_shm_paint(matron_fb_t *fb) {
    pthread_mutex_lock(&paint_lock);
    if (!closed) {
        cairo_paint(fb->cairo);
        cairo_surface_flush(fb->surface);
        remote_frame(cairo_image_surface_get_data(fb->surface), cairo_image_surface_get_stride(fb->surface));
    }
    pthread_mutex_unlock(&paint_lock);
}

static void screen_shm_bind(matron_fb_t *fb, cairo_surface_t *surface) {
    pthread_mutex_lock(&paint_lock);
    if (!closed) {
        source = surface;
        cairo_set_operator(fb->cairo, CAIRO_OPERATOR_SOURCE);
        cairo_set_source_surface(fb->cairo, surface, 0, 0);
    }
    pthread_mutex_unlock(&paint_lock);
}
