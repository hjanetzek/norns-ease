// screen_dlist: what the screen draws, recorded as a display list (linux/display-list.md) for
// hosts that draw it at their own size; published at every update (platform/linux/remote.c).
// screen.cc calls these while it draws on the screen itself (not into an image), on the screen
// thread
#pragma once

#include <cairo.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    DL_SAVE = 0x01,
    DL_RESTORE = 0x02,
    DL_MATRIX = 0x03,
    DL_CLEAR = 0x04,
    DL_LEVEL = 0x05,
    DL_LINE_WIDTH = 0x06,
    DL_LINE_CAP = 0x07,
    DL_LINE_JOIN = 0x08,
    DL_MITER_LIMIT = 0x09,
    DL_ANTIALIAS = 0x0A,
    DL_OPERATOR = 0x0B,
    DL_FONT = 0x0C,
    DL_MOVE = 0x10,
    DL_LINE = 0x11,
    DL_CURVE = 0x12,
    DL_ARC = 0x13,
    DL_RECT = 0x14,
    DL_CLOSE = 0x15,
    DL_STROKE = 0x20,
    DL_FILL = 0x21,
    DL_TEXT = 0x30,
    DL_MASK = 0x31,
    DL_TEXT_INFO = 0x32,
    DL_BITMAP = 0x40,
    DL_IMAGE = 0x41,
};

#define DL_MAX_OPS 4096

// a new frame at screen.clear(): CLEAR, then the whole state of cr (level and face as norns
// has them: cairo keeps neither as a number)
void dl_clear(cairo_t *cr, int level, int face);
// what cannot be recorded exactly: the frame becomes a bitmap until the next clear
void dl_spoil(void);
// an op with no payload, or with n floats
void dl_op(int code);
void dl_floats(int code, const double *v, int n);
void dl_u32(int code, uint32_t v);
void dl_font(int face, double size);
// the matrix cr has now
void dl_matrix(cairo_t *cr);
// text at cr's current point, before cairo_show_text draws it: its glyphs (an outline font),
// or a mask of it drawn at 1x (bitmap: a bitmap font, whose file is "bmp/...")
void dl_text(cairo_t *cr, const char *utf8, int face, const char *file, int bitmap);
// an image (display_png, a screen surface) drawn at x, y (user coordinates) with cr's operator:
// the region left, top, w, h of it
void dl_image(cairo_surface_t *img, double left, double top, double w, double h, double x, double y);
// canvas pixels as they are now (what screen.poke set)
void dl_pixels(cairo_surface_t *canvas, int x, int y, int w, int h);
// the frame so far to the shared memory: the list, or the canvas as one bitmap
void dl_publish(cairo_surface_t *canvas);

#ifdef __cplusplus
}
#endif
