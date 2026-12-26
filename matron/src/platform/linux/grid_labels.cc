// grid_labels.cc: see grid_labels.h
#include "grid_labels.h"

#include <pthread.h>
#include <string.h>

#include <lauxlib.h>
#include <lua.h>

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static grid_labels_t labels;
static void (*listener)(void);

uint32_t grid_labels_get(grid_labels_t *out) {
    pthread_mutex_lock(&lock);
    *out = labels;
    pthread_mutex_unlock(&lock);
    return out->version;
}

uint32_t grid_labels_version(void) {
    return __atomic_load_n(&labels.version, __ATOMIC_ACQUIRE);
}

void grid_labels_listen(void (*changed)(void)) {
    listener = changed;
}

static void copy_string(char *dst, size_t size, lua_State *l, int index) {
    memset(dst, 0, size);
    size_t n = 0;
    const char *s = lua_isstring(l, index) ? lua_tolstring(l, index, &n) : NULL;
    if (s) memcpy(dst, s, n < size - 1 ? n : size - 1);
}

static void field_string(lua_State *l, const char *key, char *dst, size_t size) {
    lua_getfield(l, 1, key);
    copy_string(dst, size, l, -1);
    lua_pop(l, 1);
}

static int field_int(lua_State *l, const char *key) {
    lua_getfield(l, 1, key);
    int v = (int)lua_tointeger(l, -1);
    lua_pop(l, 1);
    return v;
}

static int clamp(int v, int lo, int hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

int grid_labels_lua(lua_State *l) {
    static grid_labels_t next; // matron's thread only
    uint32_t version = labels.version;
    memset(&next, 0, sizeof next);
    if (lua_istable(l, 1)) {
        next.cols = clamp(field_int(l, "cols"), 0, GRID_LABELS_MAX);
        next.rows = clamp(field_int(l, "rows"), 0, GRID_LABELS_MAX);
        lua_getfield(l, 1, "overlay");
        next.from_overlay = lua_toboolean(l, -1);
        lua_pop(l, 1);
        field_string(l, "script", next.script, sizeof next.script);
        field_string(l, "title", next.title, sizeof next.title);
        lua_getfield(l, 1, "keys");
        if (lua_istable(l, -1)) {
            for (int y = 0; y < next.rows; y++) {
                lua_rawgeti(l, -1, y + 1);
                if (lua_istable(l, -1)) {
                    for (int x = 0; x < next.cols; x++) {
                        lua_rawgeti(l, -1, x + 1);
                        copy_string(next.key[y][x], GRID_LABELS_NAME, l, -1);
                        lua_pop(l, 1);
                    }
                }
                lua_pop(l, 1);
            }
        }
        lua_pop(l, 1);
        lua_getfield(l, 1, "groups");
        if (lua_istable(l, -1)) {
            int n = (int)luaL_len(l, -1);
            for (int i = 1; i <= n && next.group_count < GRID_LABELS_GROUPS; i++) {
                lua_rawgeti(l, -1, i);
                if (lua_istable(l, -1)) {
                    int v[4];
                    for (int k = 0; k < 4; k++) {
                        lua_rawgeti(l, -1, k + 1);
                        v[k] = (int)lua_tointeger(l, -1) - 1; // Lua's 1-based keys
                        lua_pop(l, 1);
                    }
                    if (v[0] >= 0 && v[1] >= 0 && v[2] >= v[0] && v[3] >= v[1] && v[2] < GRID_LABELS_MAX &&
                        v[3] < GRID_LABELS_MAX) {
                        grid_labels_group_t *g = &next.group[next.group_count++];
                        g->x1 = (uint8_t)v[0], g->y1 = (uint8_t)v[1], g->x2 = (uint8_t)v[2], g->y2 = (uint8_t)v[3];
                        lua_rawgeti(l, -1, 5);
                        copy_string(g->name, sizeof g->name, l, -1);
                        lua_pop(l, 1);
                    }
                }
                lua_pop(l, 1);
            }
        }
        lua_pop(l, 1);
    }
    // the same as before: nothing to tell
    next.version = version;
    if (version && !memcmp(&next, &labels, sizeof next)) return 0;
    pthread_mutex_lock(&lock);
    next.version = version + 1;
    labels = next;
    pthread_mutex_unlock(&lock);
    if (listener) listener();
    return 0;
}
