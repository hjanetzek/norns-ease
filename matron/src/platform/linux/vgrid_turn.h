// the virtual grid's rotation, and telling the virtual devices (vgrid_device.c) from real ones
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

// the rotation the script gave the virtual grid (0-3, quarter turns): the window stands to match
extern void vgrid_set_rotation(int rotation);
extern int vgrid_rotation(void);
// a function that hears of a new rotation (the grid's window)
extern void vgrid_rotation_listen(void (*changed)(void *ctx), void *ctx);
// the key on the unturned grid that the turned one calls x,y. cols/rows: the unturned size
extern void vgrid_turned(int rotation, int cols, int rows, int x, int y, int *px, int *py);
// 1: a path of the virtual grid, 2: of the virtual arc (vgrid_device.c), 0: a real device
extern int vgrid_is_virtual(const char *path);

#ifdef __cplusplus
}
#endif
