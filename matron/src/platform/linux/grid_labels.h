// grid_labels.h: what the running script's grid keys do now (the grid_labels mod, mods/grid_labels):
// a title, a name per key, groups of keys. Lua hands them over with _norns.grid_labels(layout); the
// desktop window draws them, the ease-mpe surface client (headless_devices.cc) publishes them.
#pragma once
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define GRID_LABELS_MAX 32 // columns and rows, as easempe_surface.h
#define GRID_LABELS_NAME 8 // bytes of a key's name, NUL-padded
#define GRID_LABELS_GROUPS 32

typedef struct {
    uint8_t x1, y1, x2, y2; // 0-based, inclusive
    char name[16];
} grid_labels_group_t;

typedef struct {
    uint32_t version;       // moves with every change; 0: never set
    int cols, rows;         // 0: no names (no script, or one without them)
    int from_overlay;       // the names come from an overlay, not the script
    char script[32];
    char title[64];
    char key[GRID_LABELS_MAX][GRID_LABELS_MAX][GRID_LABELS_NAME]; // [y][x]
    int group_count;
    grid_labels_group_t group[GRID_LABELS_GROUPS];
} grid_labels_t;

// a copy of the current labels; returns their version (0: none yet)
uint32_t grid_labels_get(grid_labels_t *out);
// the current version, cheap: whether a copy is worth taking
uint32_t grid_labels_version(void);
// called (from matron's thread) after every change
void grid_labels_listen(void (*changed)(void));

#ifdef __cplusplus
}

struct lua_State;
// _norns.grid_labels(layout | nil): layout = {script, overlay, title, cols, rows,
// keys = {[y] = {[x] = name}}, groups = {{x1, y1, x2, y2, name}}} (1-based, as Lua)
int grid_labels_lua(struct lua_State *l);
#endif
