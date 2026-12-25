#pragma once

#include "hardware/io.h"

#ifdef __cplusplus
extern "C" {
#endif

#ifdef NORNS_DESKTOP
extern screen_ops_t screen_sdl_ops;
#endif
extern screen_ops_t screen_shm_ops; // no window: the shared memory only (screen/shm.cc)

#ifdef __cplusplus
}
#endif
