/*
 * menu.h: the popup menus of Noodles' windows and the DAW plugin, drawn with cairo inside the
 * window that asks for them (Wayland lets no program place a window of its own, and a plugin's
 * popups misbehave in some hosts). no SDL here: the window feeds it the mouse and keys.
 *
 * a submenu opens in the menu's place, with a "back" row on top, so that a menu fits even a
 * small window; a list longer than the window scrolls (wheel, arrow keys, or the rows at its ends).
 */
#pragma once

#include <cairo.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct menu menu_t;

enum {
    MENU_CHECKED = 1,  // a tick before it
    MENU_DISABLED = 2, // grey, not chosen
    MENU_TITLE = 4,    // a heading: grey, not chosen
};

// building. labels are copied (UTF-8); a tab in a label puts what follows on the right
menu_t *menu_new(void);
void menu_add(menu_t *m, const char *label, int id, int flags);
void menu_separator(menu_t *m);
menu_t *menu_add_sub(menu_t *m, const char *label); // the submenu, owned by m
void menu_free(menu_t *m);                          // with its submenus
int menu_count(const menu_t *m);                    // rows, separators included

// what an event did
enum {
    MENU_OPEN = -2,   // still open (redraw if menu_dirty says so)
    MENU_CANCEL = -1, // closed, nothing chosen
    // >= 0: closed, this id chosen
};

// keys for menu_key
enum { MENU_KEY_UP = 1, MENU_KEY_DOWN, MENU_KEY_LEFT, MENU_KEY_RIGHT, MENU_KEY_ENTER, MENU_KEY_ESCAPE };

typedef struct menu_view menu_view_t;

// the menu shown at x, y (where the mouse was) in a window of w x h (in the units events and
// drawing use); scale: the window's scale, for the size of the text. takes m over
menu_view_t *menu_view_open(menu_t *m, double x, double y, double w, double h, double scale);
void menu_view_close(menu_view_t *v); // and frees the menu
void menu_view_resize(menu_view_t *v, double w, double h);

// on top of whatever the window drew
void menu_view_draw(menu_view_t *v, cairo_t *cr);
int menu_view_dirty(menu_view_t *v); // something changed since the last draw

// the events. motion: the row under the mouse lights. a click outside closes it
int menu_view_motion(menu_view_t *v, double x, double y);
int menu_view_button(menu_view_t *v, double x, double y, int down);
int menu_view_wheel(menu_view_t *v, double x, double y, int dy); // dy > 0: up
int menu_view_key(menu_view_t *v, int key);

#ifdef __cplusplus
}
#endif
