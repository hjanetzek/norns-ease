// one popup menu at a time on one of Noodles' windows (plugin/menu.h, drawn inside the window)
#pragma once

#include <SDL2/SDL.h>

#include <functional>

#include "../../../../plugin/menu.h"

// shows m (taken over) at x, y of win, at the window's scale. picked(id) runs on the window
// thread once something is chosen; nothing runs if the menu is closed without a choice
void window_menu_show(SDL_Window *win, menu_t *m, int x, int y, double scale, std::function<void(int)> picked);
// at the mouse
void window_menu_show_here(SDL_Window *win, menu_t *m, double scale, std::function<void(int)> picked);
bool window_menu_open(void);
// an event for the open menu: true when the menu took it
bool window_menu_handle(const SDL_Event &ev);
// how a window is drawn again (the menu changed): set once by the window code
void window_menu_redraw_with(void (*redraw)(SDL_Window *win));
// called by each window right before it presents its surface: the menu on top, if it is on win
void window_menu_present(SDL_Window *win, SDL_Surface *dst);
