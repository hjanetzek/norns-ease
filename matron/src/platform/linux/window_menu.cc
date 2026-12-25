/*
 * window_menu.cc: see window_menu.h
 */
#include "window_menu.h"

#include <cairo.h>

static SDL_Window *on;
static menu_view_t *view;
static std::function<void(int)> on_pick;
static void (*redraw_window)(SDL_Window *win);

void window_menu_redraw_with(void (*redraw)(SDL_Window *win)) {
    redraw_window = redraw;
}

static void repaint(SDL_Window *win) {
    if (win && redraw_window) redraw_window(win);
}

static void close_menu(void) {
    SDL_Window *was = on;
    menu_view_close(view);
    view = NULL;
    on = NULL;
    repaint(was); // the window without it
}

void window_menu_show(SDL_Window *win, menu_t *m, int x, int y, double scale, std::function<void(int)> picked) {
    if (view) close_menu();
    if (!win || !m) {
        menu_free(m);
        return;
    }
    int w, h;
    SDL_GetWindowSize(win, &w, &h);
    view = menu_view_open(m, x, y, w, h, scale);
    on = win;
    on_pick = std::move(picked);
    repaint(win);
}

void window_menu_show_here(SDL_Window *win, menu_t *m, double scale, std::function<void(int)> picked) {
    int x = 0, y = 0;
    SDL_GetMouseState(&x, &y);
    window_menu_show(win, m, x, y, scale, std::move(picked));
}

bool window_menu_open(void) {
    return view != NULL;
}

static int key_of(SDL_Keycode k) {
    switch (k) {
    case SDLK_UP: return MENU_KEY_UP;
    case SDLK_DOWN: return MENU_KEY_DOWN;
    case SDLK_LEFT: case SDLK_BACKSPACE: return MENU_KEY_LEFT;
    case SDLK_RIGHT: return MENU_KEY_RIGHT;
    case SDLK_RETURN: case SDLK_KP_ENTER: case SDLK_SPACE: return MENU_KEY_ENTER;
    case SDLK_ESCAPE: return MENU_KEY_ESCAPE;
    default: return 0;
    }
}

bool window_menu_handle(const SDL_Event &ev) {
    if (!view) return false;
    const Uint32 id = SDL_GetWindowID(on);
    int r = MENU_OPEN;
    switch (ev.type) {
    case SDL_MOUSEMOTION:
        if (ev.motion.windowID != id) return false;
        r = menu_view_motion(view, ev.motion.x, ev.motion.y);
        break;
    case SDL_MOUSEBUTTONDOWN:
    case SDL_MOUSEBUTTONUP:
        if (ev.button.windowID != id) { // a click on another window closes it, and goes on there
            if (ev.type == SDL_MOUSEBUTTONDOWN) close_menu();
            return false;
        }
        r = menu_view_button(view, ev.button.x, ev.button.y, ev.type == SDL_MOUSEBUTTONDOWN);
        break;
    case SDL_MOUSEWHEEL:
        if (ev.wheel.windowID != id) return false;
        r = menu_view_wheel(view, 0, 0, ev.wheel.y);
        break;
    case SDL_KEYDOWN:
        if (!key_of(ev.key.keysym.sym)) return true; // the keys do not reach norns meanwhile
        r = menu_view_key(view, key_of(ev.key.keysym.sym));
        break;
    case SDL_KEYUP:
        return true;
    case SDL_WINDOWEVENT:
        if (ev.window.windowID != id) return false;
        if (ev.window.event == SDL_WINDOWEVENT_SIZE_CHANGED) {
            menu_view_resize(view, ev.window.data1, ev.window.data2);
        } else if (ev.window.event == SDL_WINDOWEVENT_CLOSE) { // (it stays open when the focus goes elsewhere)
            close_menu();
        }
        return false; // the window still hears of it
    default:
        return false;
    }
    if (r == MENU_OPEN) {
        if (menu_view_dirty(view)) repaint(on);
        return true;
    }
    std::function<void(int)> picked = on_pick;
    close_menu();
    if (r >= 0 && picked) picked(r);
    return true;
}

void window_menu_present(SDL_Window *win, SDL_Surface *dst) {
    // cairo's RGB24 is these two in memory
    if (!view || win != on || !dst ||
        (dst->format->format != SDL_PIXELFORMAT_RGB888 && dst->format->format != SDL_PIXELFORMAT_ARGB8888))
        return;
    if (SDL_MUSTLOCK(dst)) SDL_LockSurface(dst);
    cairo_surface_t *s =
        cairo_image_surface_create_for_data((unsigned char *)dst->pixels, CAIRO_FORMAT_RGB24, dst->w, dst->h, dst->pitch);
    cairo_t *cr = cairo_create(s);
    int w, h;
    SDL_GetWindowSize(win, &w, &h);
    if (w > 0 && h > 0) cairo_scale(cr, (double)dst->w / w, (double)dst->h / h); // events are in window units
    menu_view_draw(view, cr);
    cairo_destroy(cr);
    cairo_surface_destroy(s);
    if (SDL_MUSTLOCK(dst)) SDL_UnlockSurface(dst);
}
