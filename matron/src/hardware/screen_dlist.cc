/*
 * screen_dlist.cc: see screen_dlist.h and linux/display-list.md
 */
#include "platform/linux/headless_devices.h" // the surface's display: the same frame
#include "hardware/screen_dlist.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include <vector>

#include "platform/linux/remote.h"

#define DL_MAX_BYTES 131072 // what the shared memory's DLIST block holds (NSHM_DLIST_BYTES)

static std::vector<uint8_t> list(16, 0); // header, then the ops
static uint32_t count;
static bool valid; // a frame begun at a clear, and nothing unrecordable since

static void put(const void *p, size_t n) {
    const uint8_t *b = (const uint8_t *)p;
    list.insert(list.end(), b, b + n);
}

static void put_u32(uint32_t v) {
    put(&v, 4);
}

static void put_f32(double v) {
    float f = (float)v;
    put(&f, 4);
}

static void pad(void) {
    while (list.size() % 4) list.push_back(0);
}

// an op's head; its length is filled in by end()
static size_t begin(int code) {
    size_t at = list.size();
    uint16_t head[2] = {(uint16_t)code, 0};
    put(head, 4);
    put_u32(0);
    return at;
}

static void end(size_t at) {
    pad();
    uint32_t len = (uint32_t)(list.size() - at - 8);
    memcpy(&list[at + 4], &len, 4);
    if (++count > DL_MAX_OPS || list.size() > DL_MAX_BYTES - 64) valid = false;
}

static bool recording(void) {
    return valid;
}

void dl_spoil(void) {
    valid = false;
}

void dl_op(int code) {
    if (!recording()) return;
    end(begin(code));
}

void dl_floats(int code, const double *v, int n) {
    if (!recording()) return;
    size_t at = begin(code);
    for (int i = 0; i < n; i++) put_f32(v[i]);
    end(at);
}

void dl_u32(int code, uint32_t v) {
    if (!recording()) return;
    size_t at = begin(code);
    put_u32(v);
    end(at);
}

void dl_font(int face, double size) {
    if (!recording()) return;
    size_t at = begin(DL_FONT);
    put_u32((uint32_t)face);
    put_f32(size);
    end(at);
}

void dl_matrix(cairo_t *cr) {
    if (!recording()) return;
    cairo_matrix_t m;
    cairo_get_matrix(cr, &m);
    double v[6] = {m.xx, m.yx, m.xy, m.yy, m.x0, m.y0};
    dl_floats(DL_MATRIX, v, 6);
}

void dl_clear(cairo_t *cr, int level, int face) {
    list.assign(16, 0);
    count = 0;
    valid = true;
    dl_op(DL_CLEAR);
    dl_matrix(cr);
    dl_u32(DL_LEVEL, (uint32_t)level);
    double w = cairo_get_line_width(cr), miter = cairo_get_miter_limit(cr);
    dl_floats(DL_LINE_WIDTH, &w, 1);
    dl_u32(DL_LINE_CAP, (uint32_t)cairo_get_line_cap(cr));
    dl_u32(DL_LINE_JOIN, (uint32_t)cairo_get_line_join(cr));
    dl_floats(DL_MITER_LIMIT, &miter, 1);
    dl_u32(DL_ANTIALIAS, cairo_get_antialias(cr) == CAIRO_ANTIALIAS_NONE ? 0 : 1);
    dl_u32(DL_OPERATOR, CAIRO_OPERATOR_OVER);
    cairo_matrix_t fm;
    cairo_get_font_matrix(cr, &fm);
    dl_font(face, fm.yy);
}

// a mask of the text drawn at 1x as cairo draws it, cropped to its ink
static void text_mask(cairo_t *cr, const char *utf8) {
    cairo_surface_t *m = cairo_image_surface_create(CAIRO_FORMAT_A8, 128, 64);
    cairo_t *c = cairo_create(m);
    cairo_matrix_t mat;
    cairo_get_matrix(cr, &mat);
    cairo_set_matrix(c, &mat);
    cairo_set_font_face(c, cairo_get_font_face(cr));
    cairo_matrix_t fm;
    cairo_get_font_matrix(cr, &fm);
    cairo_set_font_matrix(c, &fm);
    cairo_font_options_t *fo = cairo_font_options_create();
    cairo_get_font_options(cr, fo);
    cairo_set_font_options(c, fo);
    cairo_font_options_destroy(fo);
    double x, y;
    cairo_get_current_point(cr, &x, &y);
    cairo_move_to(c, x, y);
    cairo_show_text(c, utf8);
    cairo_destroy(c);
    cairo_surface_flush(m);
    const uint8_t *a = cairo_image_surface_get_data(m);
    int stride = cairo_image_surface_get_stride(m);
    int x0 = 128, y0 = 64, x1 = -1, y1 = -1;
    for (int j = 0; j < 64; j++)
        for (int i = 0; i < 128; i++)
            if (a[j * stride + i]) {
                if (i < x0) x0 = i;
                if (i > x1) x1 = i;
                if (j < y0) y0 = j;
                if (j > y1) y1 = j;
            }
    if (x1 >= 0) {
        int w = x1 - x0 + 1, h = y1 - y0 + 1;
        size_t at = begin(DL_MASK);
        put_f32(x0), put_f32(y0), put_f32(w), put_f32(h);
        put_u32((uint32_t)w), put_u32((uint32_t)h);
        for (int j = y0; j <= y1; j++) put(a + j * stride + x0, (size_t)w);
        end(at);
    }
    cairo_surface_destroy(m);
}

// what the next TEXT or MASK shows, for a host that draws the text its own way: the pen
// position, norns' font and size, the extents as screen.text_extents gives them, the text
static void text_info(cairo_t *cr, const char *utf8, int face, int next) {
    double x, y;
    cairo_get_current_point(cr, &x, &y);
    cairo_matrix_t fm;
    cairo_get_font_matrix(cr, &fm);
    cairo_text_extents_t e;
    cairo_text_extents(cr, utf8, &e);
    size_t len = strlen(utf8);
    size_t at = begin(DL_TEXT_INFO);
    put_f32(x), put_f32(y), put_f32(fm.yy);
    put_u32((uint32_t)face), put_u32((uint32_t)next);
    put_f32(e.x_bearing), put_f32(e.y_bearing), put_f32(e.width), put_f32(e.height), put_f32(e.x_advance);
    put_u32((uint32_t)len);
    put(utf8, len);
    end(at);
}

void dl_text(cairo_t *cr, const char *utf8, int face, const char *file, int bitmap) {
    if (!recording() || !cairo_has_current_point(cr) || !utf8 || !*utf8) return;
    text_info(cr, utf8, face, bitmap ? DL_MASK : DL_TEXT);
    if (bitmap) {
        text_mask(cr, utf8);
        return;
    }
    double x, y;
    cairo_get_current_point(cr, &x, &y);
    cairo_glyph_t *glyphs = NULL;
    int n = 0;
    if (cairo_scaled_font_text_to_glyphs(cairo_get_scaled_font(cr), x, y, utf8, -1, &glyphs, &n, NULL, NULL,
                                         NULL) != CAIRO_STATUS_SUCCESS) {
        dl_spoil();
        return;
    }
    cairo_matrix_t fm;
    cairo_get_font_matrix(cr, &fm);
    size_t text_len = strlen(utf8), file_len = strlen(file);
    size_t at = begin(DL_TEXT);
    put_f32(fm.yy);
    put_u32((uint32_t)face);
    put_u32((uint32_t)n);
    put_u32((uint32_t)text_len);
    put_u32((uint32_t)file_len);
    for (int i = 0; i < n; i++) {
        put_u32((uint32_t)glyphs[i].index);
        put_f32(glyphs[i].x);
        put_f32(glyphs[i].y);
    }
    put(utf8, text_len);
    put(file, file_len);
    end(at);
    cairo_glyph_free(glyphs);
}

void dl_image(cairo_surface_t *img, double left, double top, double w, double h, double x, double y) {
    int pw = (int)ceil(w), ph = (int)ceil(h);
    if (!recording() || pw <= 0 || ph <= 0) return;
    // the region as ARGB32 (the image may be RGB24 or A8)
    cairo_surface_t *argb = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, pw, ph);
    cairo_t *c = cairo_create(argb);
    cairo_set_operator(c, CAIRO_OPERATOR_SOURCE);
    cairo_set_source_surface(c, img, -left, -top);
    cairo_paint(c);
    cairo_destroy(c);
    cairo_surface_flush(argb);
    const uint8_t *data = cairo_image_surface_get_data(argb);
    int stride = cairo_image_surface_get_stride(argb);
    size_t at = begin(DL_IMAGE);
    put_f32(x), put_f32(y), put_f32(w), put_f32(h);
    put_u32((uint32_t)pw), put_u32((uint32_t)ph), put_u32(1);
    for (int j = 0; j < ph; j++) put(data + j * stride, (size_t)pw * 4);
    end(at);
    cairo_surface_destroy(argb);
}

void dl_pixels(cairo_surface_t *canvas, int x, int y, int w, int h) {
    if (!recording() || w <= 0 || h <= 0) return;
    cairo_surface_flush(canvas);
    const uint8_t *data = cairo_image_surface_get_data(canvas);
    int stride = cairo_image_surface_get_stride(canvas);
    size_t at = begin(DL_BITMAP);
    put_f32(x), put_f32(y), put_f32(w), put_f32(h);
    put_u32((uint32_t)w), put_u32((uint32_t)h), put_u32(1);
    for (int j = y; j < y + h; j++) put(data + j * stride + x * 4, (size_t)w * 4);
    end(at);
}

static void header(std::vector<uint8_t> &b, uint32_t ops, uint16_t flags) {
    b[0] = 'N', b[1] = 'D', b[2] = 1, b[3] = 16;
    uint16_t wh[2] = {128, 64};
    memcpy(&b[4], wh, 4);
    memcpy(&b[8], &ops, 4);
    memcpy(&b[12], &flags, 2);
    b[14] = b[15] = 0;
}

void dl_publish(cairo_surface_t *canvas) {
    if (valid) {
        header(list, count, 0);
        remote_dlist(list.data(), list.size());
        headless_surface_display(list.data(), list.size());
        return;
    }
    // the canvas, as one bitmap
    static std::vector<uint8_t> frame;
    frame.assign(16, 0);
    std::vector<uint8_t> keep;
    keep.swap(list);
    uint32_t kept = count;
    list.swap(frame);
    count = 0;
    bool was = valid;
    valid = true;
    dl_pixels(canvas, 0, 0, 128, 64);
    header(list, 1, 1);
    remote_dlist(list.data(), list.size());
    headless_surface_display(list.data(), list.size());
    valid = was;
    list.swap(frame);
    keep.swap(list);
    count = kept;
}
