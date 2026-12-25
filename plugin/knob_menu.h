// the menu of one knob: which of the loaded script's parameters it turns, in its groups (menu.h)
#pragma once

#include <cstdio>
#include <string>

#include "knob_params.h"
#include "menu.h"

enum { SN_KNOB_MENU_REMOVE = 100000 };

// head: the menu's title, NULL for "Knob <k + 1>  (CC <k + 1>)"
static inline menu_t *sn_knob_menu(int k, const sn_params &p, bool running, const char *head = NULL) {
    menu_t *menu = menu_new(), *group = NULL;
    char title[48];
    snprintf(title, sizeof title, "Knob %d  (CC %d)", k + 1, k + 1);
    menu_add(menu, head ? head : title, 0, MENU_TITLE);
    menu_separator(menu);
    std::string in;
    for (size_t i = 0; i < p.list.size(); i++) {
        const sn_param &q = p.list[i];
        if (q.group != in) {
            in = q.group;
            group = in.empty() ? NULL : menu_add_sub(menu, in.c_str());
        }
        std::string text = q.name;
        if (q.knob && q.knob != k + 1) text += "\tknob " + std::to_string(q.knob);
        menu_add(group ? group : menu, text.c_str(), (int)i + 1, q.knob == k + 1 ? MENU_CHECKED : 0);
    }
    if (p.list.empty()) {
        menu_add(menu, running ? "No script with parameters is loaded" : "Noodles is not running", 0, MENU_DISABLED);
    }
    if (!p.knob[k].empty()) {
        menu_separator(menu);
        menu_add(menu, "Remove", SN_KNOB_MENU_REMOVE, 0);
    }
    return menu;
}

// what the chosen id means: the parameter's number, 0 to take the knob's away, -1 for no change
static inline int sn_knob_menu_choice(const sn_params &p, int id) {
    if (id == SN_KNOB_MENU_REMOVE) return 0;
    if (id >= 1 && (size_t)id <= p.list.size()) return p.list[id - 1].index;
    return -1;
}
