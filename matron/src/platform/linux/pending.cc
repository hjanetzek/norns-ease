/*
 * pending.cc: stand-ins for the parts of the Noodles window still written for Windows, until
 * they are ported: HARD (hw_norns.cc), the SETUP menu (settings_win.cc), sending and getting
 * scripts (send_win.cc) and installing one from a link (install_win.cc). each says so once.
 */
#include <stdio.h>

#include <string>

#include "hw_norns.h"
#include "install_win.h"
#include "send_win.h"
#include "settings_win.h"

static void not_yet(const char *what) {
    fprintf(stderr, "noodles: %s is not ported to Linux yet\n", what);
}

void hw_listen(void (*)(int, bool), void (*)(const unsigned char *), void (*)(const char *)) {}
void hw_switch(bool on) {
    if (on) not_yet("HARD (controlling a hardware norns)");
}
int hw_state(void) { return HW_OFF; }
void hw_key(int, int) {}
void hw_enc(int, int) {}
void hw_nudge(int, int) {}
void hw_ask(const char *) {}
void hw_page(int) {}
int hw_page_read(void) { return 0; }
void hw_page_listen(void (*)(void)) {}
void hw_midi(int, int, int) {}
void hw_knob(int, const char *) {}
void hw_sim_listen(void (*)(void), void (*)(void)) {}
void hw_sim(void) {}
void hw_grid_read(uint8_t level[16][16]) {
    for (int y = 0; y < 16; y++)
        for (int x = 0; x < 16; x++) level[y][x] = 0;
}
void hw_arc_read(uint8_t level[4][64]) {
    for (int r = 0; r < 4; r++)
        for (int i = 0; i < 64; i++) level[r][i] = 0;
}
void hw_grid_key(int, int, int) {}
void hw_arc_turn(int, int) {}
void hw_arc_key(int, int) {}

bool settings_menu(SDL_Window *, std::string *, int *) {
    not_yet("the SETUP menu");
    return false;
}
extern "C" void settings_controller_now(const char *) {}

extern "C" void send_script(const char *) { not_yet("sending a script to norns"); }
extern "C" void get_script(void) { not_yet("getting a script from norns"); }
void install_script(void) { not_yet("installing a script from a link"); }
