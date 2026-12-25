/*
 * libmonome on Linux reads a device's serial number from udev. the virtual grid and arc
 * (vgrid_device.c) are pseudo terminals udev knows nothing of: their name carries the serial
 * ("grid-m0000001"). linux/CMakeLists.txt builds libmonome's udev lookup under another name,
 * monome_udev_get_dev_serial, and this one in front of it.
 */
#include <stdlib.h>
#include <string.h>

char *monome_udev_get_dev_serial(const char *path);

char *monome_platform_get_dev_serial(const char *path) {
    const char *name = strrchr(path, '/');
    name = name ? name + 1 : path;
    if (!strncmp(name, "grid-", 5) || !strncmp(name, "arc-", 4)) {
        return strdup(strchr(name, '-') + 1);
    }
    return monome_udev_get_dev_serial(path);
}
