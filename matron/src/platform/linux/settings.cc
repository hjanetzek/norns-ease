/*
 * settings.cc: see settings.h
 */
#include "settings.h"

#include <pthread.h>
#include <stdio.h>

#include <vector>

#include "device_midi.h"
#include "hw_norns.h"
#include "jack_client.h"
#include "window_menu.h"

static pthread_mutex_t port1_lock = PTHREAD_MUTEX_INITIALIZER;
static std::string port1;

extern "C" void settings_controller_now(const char *name) {
    pthread_mutex_lock(&port1_lock);
    port1 = name ? name : "";
    pthread_mutex_unlock(&port1_lock);
}

void settings_menu(SDL_Window *win, double scale, std::function<void(int, const std::string &)> chosen) {
    // every device that can play into norns (device_midi_jack.inc)
    std::vector<std::string> inputs;
    char names[8192];
    midi_jack_input_names(names, sizeof names);
    for (char *line = strtok(names, "\n"); line; line = strtok(NULL, "\n")) inputs.push_back(line);
    pthread_mutex_lock(&port1_lock);
    const std::string now = port1;
    pthread_mutex_unlock(&port1_lock);

    menu_t *menu = menu_new();
    menu_add(menu, "Send this script to norns...", 500, 0);
    menu_add(menu, "Get a script from norns...", 501, 0);
    menu_add(menu, "Control the hardware norns", 502, hw_state() != HW_OFF ? MENU_CHECKED : 0);
    menu_add(menu, "Install a script from a link...", 503, 0);
    menu_separator(menu);
    menu_t *midi = menu_add_sub(menu, "MIDI controller");
    for (size_t i = 0; i < inputs.size() && i < 100; i++)
        menu_add(midi, inputs[i].c_str(), 400 + (int)i, inputs[i] == now ? MENU_CHECKED : 0);
    if (inputs.empty()) menu_add(midi, "No MIDI device in JACK", 0, MENU_DISABLED);
    menu_separator(menu);
    char audio[96];
    snprintf(audio, sizeof audio, "Audio: JACK, %.0f Hz, %u samples", jack_sample_rate, jack_client_get_buffer_size());
    menu_add(menu, audio, 0, MENU_DISABLED);

    window_menu_show_here(win, menu, scale, [inputs, chosen](int picked) {
        if (picked >= 500 && picked <= 503) chosen(picked - 499, "");
        else if (picked >= 400 && picked < 400 + (int)inputs.size()) chosen(0, inputs[picked - 400]);
    });
}
