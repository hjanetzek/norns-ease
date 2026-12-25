/*
 * menu.c: see menu.h
 */
#include "menu.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    char *label; // NULL: a separator
    char *right; // after a tab in the label, NULL if none
    int id, flags;
    menu_t *sub;
} item_t;

struct menu {
    item_t *items;
    int n, cap;
};

menu_t *menu_new(void) {
    return (menu_t *)calloc(1, sizeof(menu_t));
}

static item_t *push(menu_t *m) {
    if (m->n == m->cap) {
        m->cap = m->cap ? m->cap * 2 : 16;
        m->items = (item_t *)realloc(m->items, (size_t)m->cap * sizeof(item_t));
    }
    item_t *it = &m->items[m->n++];
    memset(it, 0, sizeof *it);
    return it;
}

static void set_label(item_t *it, const char *label) {
    const char *tab = strchr(label, '\t');
    it->label = tab ? strndup(label, (size_t)(tab - label)) : strdup(label);
    it->right = tab ? strdup(tab + 1) : NULL;
}

void menu_add(menu_t *m, const char *label, int id, int flags) {
    item_t *it = push(m);
    set_label(it, label);
    it->id = id;
    it->flags = flags;
}

void menu_separator(menu_t *m) {
    push(m);
}

menu_t *menu_add_sub(menu_t *m, const char *label) {
    item_t *it = push(m);
    set_label(it, label);
    it->id = -1;
    it->sub = menu_new();
    return it->sub;
}

void menu_free(menu_t *m) {
    if (!m) return;
    for (int i = 0; i < m->n; i++) {
        free(m->items[i].label);
        free(m->items[i].right);
        menu_free(m->items[i].sub);
    }
    free(m->items);
    free(m);
}

int menu_count(const menu_t *m) {
    return m->n;
}

//--- showing one

#define STACK 8

struct menu_view {
    menu_t *root;
    menu_t *stack[STACK]; // the submenus opened, root first
    int depth;
    double ax, ay;        // where it was opened
    double w, h, s;       // the window, its scale
    double x, y, bw, bh;  // the box
    double row, sep;      // heights
    int first;            // the first row shown (scrolled)
    int shown;            // how many fit
    int hover;            // the row under the mouse (index in the menu, -1 none; -2 the back row)
    int dirty;
    int pressed_inside;   // the press that opened it is not a choice
};

static menu_t *current(const menu_view_t *v) {
    return v->stack[v->depth];
}

static int has_back(const menu_view_t *v) {
    return v->depth > 0;
}

static int is_row(const item_t *it) {
    return it->label != NULL;
}

static int choosable(const item_t *it) {
    return it->label && !(it->flags & (MENU_DISABLED | MENU_TITLE));
}

// the text sizes, with a throwaway surface
static double text_width(const char *s, double size, int bold) {
    cairo_surface_t *sf = cairo_image_surface_create(CAIRO_FORMAT_A8, 1, 1);
    cairo_t *cr = cairo_create(sf);
    cairo_select_font_face(cr, "Helvetica Neue", CAIRO_FONT_SLANT_NORMAL,
                           bold ? CAIRO_FONT_WEIGHT_BOLD : CAIRO_FONT_WEIGHT_NORMAL);
    cairo_set_font_size(cr, size);
    cairo_text_extents_t e;
    cairo_text_extents(cr, s, &e);
    cairo_destroy(cr);
    cairo_surface_destroy(sf);
    return e.x_advance;
}

#define PAD 8.0
#define FONT 13.0

static double height_of(const menu_view_t *v, const item_t *it) {
    return is_row(it) ? v->row : v->sep;
}

// the box for the current menu: where it was opened, kept inside the window
static void layout(menu_view_t *v) {
    const menu_t *m = current(v);
    const double s = v->s, font = FONT * s;
    v->row = round(22 * s);
    v->sep = round(9 * s);
    double wid = 0, right = 0;
    for (int i = 0; i < m->n; i++) {
        const item_t *it = &m->items[i];
        if (!it->label) continue;
        double t = text_width(it->label, font, it->flags & MENU_TITLE);
        if (t > wid) wid = t;
        if (it->right) {
            double r = text_width(it->right, font, 0);
            if (r > right) right = r;
        }
        if (it->sub && 12 * s > right) right = 12 * s;
    }
    if (has_back(v)) {
        double t = text_width("< back", font, 0);
        if (t > wid) wid = t;
    }
    const double tick = 18 * s;
    v->bw = tick + wid + (right > 0 ? 24 * s + right : 0) + 2 * PAD * s;
    if (v->bw > v->w - 4) v->bw = v->w - 4;
    double total = 2 * 4 * s + (has_back(v) ? v->row + v->sep : 0);
    for (int i = 0; i < m->n; i++) total += height_of(v, &m->items[i]);
    v->bh = total;
    if (v->bh > v->h - 4) v->bh = v->h - 4;
    v->x = v->ax;
    v->y = v->ay;
    if (v->x + v->bw > v->w - 2) v->x = v->w - 2 - v->bw;
    if (v->y + v->bh > v->h - 2) v->y = v->h - 2 - v->bh;
    if (v->x < 2) v->x = 2;
    if (v->y < 2) v->y = 2;
    // how many rows fit, from first on (a scrolled list gives one row to each end's arrow)
    double room = v->bh - 2 * 4 * s - (has_back(v) ? v->row + v->sep : 0);
    double need = 0;
    for (int i = 0; i < m->n; i++) need += height_of(v, &m->items[i]);
    if (need <= room + 0.5) {
        v->first = 0;
        v->shown = m->n;
    } else {
        room -= 2 * v->row; // the arrows
        if (v->first > m->n - 1) v->first = m->n - 1;
        if (v->first < 0) v->first = 0;
        int n = 0;
        double used = 0;
        for (int i = v->first; i < m->n && used + height_of(v, &m->items[i]) <= room + 0.5; i++) {
            used += height_of(v, &m->items[i]);
            n++;
        }
        v->shown = n;
    }
    v->dirty = 1;
}

static int scrolled(const menu_view_t *v) {
    return v->shown < current(v)->n;
}

menu_view_t *menu_view_open(menu_t *m, double x, double y, double w, double h, double scale) {
    menu_view_t *v = (menu_view_t *)calloc(1, sizeof *v);
    v->root = v->stack[0] = m;
    v->ax = x;
    v->ay = y;
    v->w = w;
    v->h = h;
    v->s = scale > 0 ? scale : 1;
    v->hover = -1;
    v->pressed_inside = 0; // the release of the press that opened it chooses nothing
    layout(v);
    return v;
}

void menu_view_close(menu_view_t *v) {
    if (!v) return;
    menu_free(v->root);
    free(v);
}

void menu_view_resize(menu_view_t *v, double w, double h) {
    v->w = w;
    v->h = h;
    layout(v);
}

int menu_view_dirty(menu_view_t *v) {
    return v->dirty;
}

// what is at x, y: an item index, -2 the back row, -3 the up arrow, -4 the down arrow, -1 nothing
// inside the box, -5 outside it
static int hit(const menu_view_t *v, double x, double y) {
    if (x < v->x || x >= v->x + v->bw || y < v->y || y >= v->y + v->bh) return -5;
    const menu_t *m = current(v);
    double at = v->y + 4 * v->s;
    if (has_back(v)) {
        if (y < at + v->row) return -2;
        at += v->row + v->sep;
    }
    if (scrolled(v)) {
        if (y < at + v->row) return -3;
        at += v->row;
    }
    for (int i = v->first; i < v->first + v->shown && i < m->n; i++) {
        double hh = height_of(v, &m->items[i]);
        if (y < at + hh) return is_row(&m->items[i]) ? i : -1;
        at += hh;
    }
    if (scrolled(v) && y < at + v->row) return -4;
    return -1;
}

static void rgb(cairo_t *cr, unsigned c, double a) {
    cairo_set_source_rgba(cr, ((c >> 16) & 255) / 255.0, ((c >> 8) & 255) / 255.0, (c & 255) / 255.0, a);
}

#define C_BOX 0x1b1b1e
#define C_LINE 0x3a3a40
#define C_TEXT 0xd4d6d9
#define C_DIM 0x6e7177
#define C_HOVER 0x2f2f34
#define C_ACCENT 0xffb04a

static void text(cairo_t *cr, const char *s, double x, double y, double size, int bold, unsigned c, double max) {
    cairo_save(cr);
    cairo_select_font_face(cr, "Helvetica Neue", CAIRO_FONT_SLANT_NORMAL,
                           bold ? CAIRO_FONT_WEIGHT_BOLD : CAIRO_FONT_WEIGHT_NORMAL);
    cairo_set_font_size(cr, size);
    rgb(cr, c, 1);
    if (max > 0) {
        cairo_rectangle(cr, x, y - size * 1.2, max, size * 2);
        cairo_clip(cr);
    }
    cairo_move_to(cr, x, y);
    cairo_show_text(cr, s);
    cairo_restore(cr);
}

static void arrow(cairo_t *cr, double cx, double cy, double r, int up, unsigned c) {
    rgb(cr, c, 1);
    cairo_move_to(cr, cx - r, cy + (up ? r / 2 : -r / 2));
    cairo_line_to(cr, cx + r, cy + (up ? r / 2 : -r / 2));
    cairo_line_to(cr, cx, cy + (up ? -r / 2 : r / 2));
    cairo_close_path(cr);
    cairo_fill(cr);
}

void menu_view_draw(menu_view_t *v, cairo_t *cr) {
    const menu_t *m = current(v);
    const double s = v->s, font = FONT * s, pad = PAD * s, tick = 18 * s;
    cairo_save(cr);
    // a shadow, the box
    cairo_rectangle(cr, v->x + 3 * s, v->y + 3 * s, v->bw, v->bh);
    cairo_set_source_rgba(cr, 0, 0, 0, 0.45);
    cairo_fill(cr);
    cairo_rectangle(cr, v->x + 0.5, v->y + 0.5, v->bw - 1, v->bh - 1);
    rgb(cr, C_BOX, 1);
    cairo_fill_preserve(cr);
    rgb(cr, C_LINE, 1);
    cairo_set_line_width(cr, 1);
    cairo_stroke(cr);

    double at = v->y + 4 * s;
    const double base = v->row * 0.68;
    const double right_edge = v->x + v->bw - pad;
    if (has_back(v)) {
        if (v->hover == -2) {
            cairo_rectangle(cr, v->x + 1, at, v->bw - 2, v->row);
            rgb(cr, C_HOVER, 1);
            cairo_fill(cr);
        }
        text(cr, "< back", v->x + pad, at + base, font, 0, C_DIM, 0);
        at += v->row;
        rgb(cr, C_LINE, 1);
        cairo_rectangle(cr, v->x + pad, round(at + v->sep / 2), v->bw - 2 * pad, 1);
        cairo_fill(cr);
        at += v->sep;
    }
    if (scrolled(v)) {
        arrow(cr, v->x + v->bw / 2, at + v->row / 2, 5 * s, 1, v->first > 0 ? C_TEXT : C_LINE);
        at += v->row;
    }
    for (int i = v->first; i < v->first + v->shown && i < m->n; i++) {
        const item_t *it = &m->items[i];
        if (!is_row(it)) {
            rgb(cr, C_LINE, 1);
            cairo_rectangle(cr, v->x + pad, round(at + v->sep / 2), v->bw - 2 * pad, 1);
            cairo_fill(cr);
            at += v->sep;
            continue;
        }
        const int lit = i == v->hover && choosable(it);
        if (lit) {
            cairo_rectangle(cr, v->x + 1, at, v->bw - 2, v->row);
            rgb(cr, C_HOVER, 1);
            cairo_fill(cr);
        }
        const unsigned c = choosable(it) ? C_TEXT : C_DIM;
        if (it->flags & MENU_CHECKED) {
            cairo_arc(cr, v->x + pad + 5 * s, at + v->row / 2, 3 * s, 0, 2 * M_PI);
            rgb(cr, C_ACCENT, 1);
            cairo_fill(cr);
        }
        double right = 0;
        if (it->right) right = text_width(it->right, font, 0);
        if (it->sub) right = 10 * s;
        text(cr, it->label, v->x + pad + tick - (it->flags & MENU_TITLE ? tick : 0), at + base, font,
             it->flags & MENU_TITLE, c, right_edge - (v->x + pad + tick) - (right > 0 ? right + 12 * s : 0));
        if (it->right) text(cr, it->right, right_edge - right, at + base, font, 0, C_DIM, 0);
        if (it->sub) { // a small arrow to the right
            rgb(cr, c, 1);
            double cx = right_edge - 4 * s, cy = at + v->row / 2;
            cairo_move_to(cr, cx - 3 * s, cy - 4 * s);
            cairo_line_to(cr, cx + 2 * s, cy);
            cairo_line_to(cr, cx - 3 * s, cy + 4 * s);
            cairo_set_line_width(cr, 1.5 * s);
            cairo_stroke(cr);
        }
        at += v->row;
    }
    if (scrolled(v)) arrow(cr, v->x + v->bw / 2, at + v->row / 2, 5 * s, 0, v->first + v->shown < m->n ? C_TEXT : C_LINE);
    cairo_restore(cr);
    v->dirty = 0;
}

static void scroll(menu_view_t *v, int rows) {
    const int was = v->first;
    v->first += rows;
    int last = current(v)->n - v->shown;
    if (v->first > last) v->first = last;
    if (v->first < 0) v->first = 0;
    if (v->first != was) layout(v);
}

static void open_sub(menu_view_t *v, menu_t *sub) {
    if (v->depth + 1 >= STACK) return;
    v->stack[++v->depth] = sub;
    v->first = 0;
    v->hover = -1;
    layout(v);
}

static void back(menu_view_t *v) {
    if (v->depth == 0) return;
    v->depth--;
    v->first = 0;
    v->hover = -1;
    layout(v);
}

int menu_view_motion(menu_view_t *v, double x, double y) {
    int h = hit(v, x, y);
    if (h < 0 && h != -2) h = -1;
    if (h != v->hover) {
        v->hover = h;
        v->dirty = 1;
    }
    return MENU_OPEN;
}

// what choosing row i does
static int choose(menu_view_t *v, int i) {
    if (i == -2) {
        back(v);
        return MENU_OPEN;
    }
    if (i < 0) return MENU_OPEN;
    item_t *it = &current(v)->items[i];
    if (it->sub) {
        open_sub(v, it->sub);
        return MENU_OPEN;
    }
    return choosable(it) ? it->id : MENU_OPEN;
}

int menu_view_button(menu_view_t *v, double x, double y, int down) {
    int h = hit(v, x, y);
    if (down) {
        v->pressed_inside = h != -5;
        if (h == -5) return MENU_CANCEL; // a click outside: closed
        if (h == -3) scroll(v, -3);
        if (h == -4) scroll(v, 3);
        return MENU_OPEN;
    }
    // the release chooses (so that press, drag and let go works, as a menu does)
    if (!v->pressed_inside) return MENU_OPEN;
    return h == -5 ? MENU_OPEN : choose(v, h);
}

int menu_view_wheel(menu_view_t *v, double x, double y, int dy) {
    (void)x;
    (void)y;
    if (scrolled(v)) scroll(v, -dy);
    return MENU_OPEN;
}

int menu_view_key(menu_view_t *v, int key) {
    const menu_t *m = current(v);
    if (key == MENU_KEY_ESCAPE) {
        if (has_back(v)) {
            back(v);
            return MENU_OPEN;
        }
        return MENU_CANCEL;
    }
    if (key == MENU_KEY_LEFT) {
        back(v);
        return MENU_OPEN;
    }
    if (key == MENU_KEY_UP || key == MENU_KEY_DOWN) {
        int step = key == MENU_KEY_DOWN ? 1 : -1, i = v->hover < 0 ? (step > 0 ? -1 : m->n) : v->hover;
        for (int n = 0; n < m->n; n++) {
            i += step;
            if (i < 0 || i >= m->n) break;
            if (choosable(&m->items[i]) || m->items[i].sub) {
                v->hover = i;
                if (i < v->first) scroll(v, i - v->first);
                if (i >= v->first + v->shown) scroll(v, i - (v->first + v->shown) + 1);
                v->dirty = 1;
                break;
            }
        }
        return MENU_OPEN;
    }
    if (key == MENU_KEY_RIGHT || key == MENU_KEY_ENTER) {
        if (v->hover >= 0 && (key == MENU_KEY_ENTER || current(v)->items[v->hover].sub)) return choose(v, v->hover);
    }
    return MENU_OPEN;
}
