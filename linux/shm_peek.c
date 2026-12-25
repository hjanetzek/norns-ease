/*
 * shm_peek: what a running Noodles shows the DAW plugin (plugin/noodles_shm.h), for development.
 *   shm-peek [screen.png]      instance NOODLES_INSTANCE (0)
 * prints the header and the blocks; with a file name it shows the screen for a moment (so that
 * the pixels are current) and saves it as a PNG, 4 times its size.
 */
#include <cairo.h>
#include <stdio.h>

#include "noodles_shm.h"

int main(int argc, char **argv) {
    nshm_reader_t r;
    nshm_reader_init(&r, nshm_instance());
    int restarted;
    char path[600];
    nshm_path(path, sizeof path, r.instance, 0);
    if (!nshm_reader_attach(&r, &restarted)) {
        printf("%s: no running Noodles\n", path);
        return 1;
    }
    nshm_header_t h;
    NSHM_READ(&r, header, h);
    printf("%s: Noodles %u, pid %u, start %08x, heartbeat %llu ms ago, features %#x\n", path, h.instance, h.pid,
           h.instance_id, (unsigned long long)(nshm_now_ms() - h.heartbeat_ms), h.features);
    static nshm_home_t home;
    static nshm_params_t params;
    nshm_grid_t grid;
    nshm_arc_t arc;
    if (NSHM_READ(&r, home, home)) printf("home: %s\n", home.path);
    if (NSHM_READ(&r, grid, grid)) printf("grid: %dx%d (frame %u)\n", grid.cols, grid.rows, grid.h.frame);
    if (NSHM_READ(&r, arc, arc)) printf("arc: %s (frame %u)\n", arc.plugged ? "plugged" : "none", arc.h.frame);
    if (NSHM_READ(&r, params, params)) printf("knob list: %u bytes (frame %u)\n", params.length, params.h.frame);
    if (argc > 1) {
        for (int i = 0; i < 6; i++) { // shown for 300 ms: Noodles sends the newest pixels
            nshm_reader_show(&r);
            usleep(50000);
        }
        static nshm_screen_t s;
        if (!NSHM_READ(&r, screen, s)) return 1;
        cairo_surface_t *img = cairo_image_surface_create(CAIRO_FORMAT_RGB24, 512, 256);
        uint32_t *px = (uint32_t *)cairo_image_surface_get_data(img);
        int stride = cairo_image_surface_get_stride(img) / 4, lit = 0;
        for (int y = 0; y < 256; y++)
            for (int x = 0; x < 512; x++) px[y * stride + x] = s.pixels[y / 4][x / 4] & 0xffffff;
        for (int y = 0; y < 64; y++)
            for (int x = 0; x < 128; x++) lit += (s.pixels[y][x] & 0xffffff) != 0;
        cairo_surface_mark_dirty(img);
        cairo_surface_write_to_png(img, argv[1]);
        printf("screen: frame %u, %d of 8192 pixels lit, style %d -> %s\n", s.h.frame, lit, s.style, argv[1]);
    }
    return 0;
}
