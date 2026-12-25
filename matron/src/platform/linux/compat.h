/*
 * compat.h for the Linux desktop build, force-included into every source (linux/CMakeLists.txt).
 *
 * lua: matron's C++ sources include the lua headers without extern "C" (on norns they link
 * against a C++-built lua). distributions ship lua 5.3 built as C, which C modules from
 * scripts expect too, so the headers are included here first with C linkage; their include
 * guards make matron's later #include <lua.h> a no-op.
 */
#pragma once

#ifdef __cplusplus
extern "C" {
#include <lauxlib.h>
#include <lua.h>
#include <lualib.h>
}
#endif
