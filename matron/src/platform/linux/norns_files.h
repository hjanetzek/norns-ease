// SETUP's scripts: a script's folder to a hardware norns and back, through maiden's file API
// there (http://norns.local:5000/api/v1/dust, NOODLES_NORNS_HOST for another host), and a
// script installed from a link by the local maiden. the work runs on threads of its own; what
// came of it is said in a message box
#pragma once

#include <SDL2/SDL.h>

// folder: the loaded script's folder under dust/code, "" if none is loaded. asks before
// writing over a script that is there already
extern "C" void send_script(const char *folder);
// the norns' scripts in a menu on win; the one picked is copied into dust/code
void get_script(SDL_Window *win, double scale);
// the link on the clipboard (maiden's ";install https://..." line or the link alone), installed
// by the local maiden once the menu on win says yes
void install_script(SDL_Window *win, double scale);
