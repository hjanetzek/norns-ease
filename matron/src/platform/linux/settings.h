// the SETUP button's menu: the scripts on a hardware norns, HARD, a script from a link, the MIDI
// controller for port 1. the soundcard is PipeWire's or jackd's business: the menu only says
// what JACK runs at
#pragma once

#include <SDL2/SDL.h>

#include <functional>
#include <string>

// at the mouse on win. chosen(script, controller): script 1 "send this script to norns",
// 2 "get a script from norns", 3 "control the hardware norns", 4 "install a script from a link",
// 0 none; controller: the MIDI device picked for port 1, "" none
void settings_menu(SDL_Window *win, double scale, std::function<void(int script, const std::string &controller)> chosen);
// the device on MIDI port 1 (lua/core/midi.lua), to tick it in the menu
extern "C" void settings_controller_now(const char *name);
