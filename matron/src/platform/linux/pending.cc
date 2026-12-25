/*
 * pending.cc: stand-ins for the parts of the Noodles window still written for Windows, until
 * they are ported: sending and getting scripts (send_win.cc) and installing one from a link
 * (install_win.cc). each says so.
 */
#include <stdio.h>

#include <string>

#include "install_win.h"
#include "send_win.h"

static void not_yet(const char *what) {
    fprintf(stderr, "noodles: %s is not ported to Linux yet\n", what);
}

extern "C" void send_script(const char *) { not_yet("sending a script to norns"); }
extern "C" void get_script(void) { not_yet("getting a script from norns"); }
void install_script(void) { not_yet("installing a script from a link"); }
