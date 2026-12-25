// norns_instance.h: which norns this process is (NORNS_INSTANCE, 0 if unset); several can run on
// one computer, sharing one SuperCollider (zynthian's chains: linux/README.md "Several norns").
// Instance N's ports are the base ones + 10 * N, its JACK clients and files are named "<name>-N"
// (crone-0, matron-midi-0... for the first).
#pragma once
#include <stdio.h>
#include <stdlib.h>

#define NORNS_INSTANCES_MAX 16

static inline int norns_instance(void) {
    const char *s = getenv("NORNS_INSTANCE");
    int n = s && *s ? atoi(s) : 0;
    return n < 0 || n >= NORNS_INSTANCES_MAX ? 0 : n;
}

// a port of this instance: base + 10 * N
static inline int norns_instance_port(int base) {
    return base + 10 * norns_instance();
}

// a name of this instance: base-N
static inline const char *norns_instance_name(const char *base, char *out, size_t size) {
    snprintf(out, size, "%s-%d", base, norns_instance());
    return out;
}
