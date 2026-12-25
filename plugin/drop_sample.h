// an audio file dropped on Noodles' window or the DAW plugin: copied into the running norns'
// dust/audio/dropped, where scripts find it. header only, for both
#pragma once

#include <fcntl.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cstdio>
#include <cstring>
#include <string>

// the same file byte for byte: dropping it twice makes no second copy
static inline bool sn_same_file(const std::string &a, const std::string &b) {
    FILE *x = fopen(a.c_str(), "rb"), *y = fopen(b.c_str(), "rb");
    bool same = x && y;
    char one[4096], two[4096];
    while (same) {
        const size_t n = fread(one, 1, sizeof(one), x), m = fread(two, 1, sizeof(two), y);
        same = n == m && memcmp(one, two, n) == 0;
        if (n < sizeof(one)) break;
    }
    if (x) fclose(x);
    if (y) fclose(y);
    return same;
}

static inline bool sn_copy_file(const std::string &from, const std::string &to) {
    int in = open(from.c_str(), O_RDONLY | O_CLOEXEC);
    if (in < 0) return false;
    int out = open(to.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
    bool ok = out >= 0;
    char buf[65536];
    ssize_t n;
    while (ok && (n = read(in, buf, sizeof buf)) > 0) ok = write(out, buf, (size_t)n) == n;
    close(in);
    if (out >= 0 && close(out) != 0) ok = false;
    if (!ok && out >= 0) unlink(to.c_str());
    return ok;
}

// home: the norns home (HOME of Noodles; the plugin reads it from the shared memory). note: what
// to tell. true: the file is there, and its name is in dropped/.last for Noodles to load (SN_DROPPED)
static inline bool sn_take_drop(const std::string &home, const std::string &from, char *note, size_t size) {
    const size_t cut = from.find_last_of('/');
    const std::string name = cut == std::string::npos ? from : from.substr(cut + 1);
    const size_t dot = name.find_last_of('.');
    const std::string stem = name.substr(0, dot), end = dot == std::string::npos ? "" : name.substr(dot);
    bool audio = false;
    for (const char *kind : {".wav", ".aif", ".aiff", ".flac", ".ogg"}) audio = audio || strcasecmp(end.c_str(), kind) == 0;
    if (!audio) {
        snprintf(note, size, "Only WAV, AIFF, FLAC and OGG files can be added");
        return false;
    }
    if (home.empty()) {
        snprintf(note, size, "Noodles is not running");
        return false;
    }
    std::string folder = home + "/dust/audio";
    mkdir(folder.c_str(), 0755);
    folder += "/dropped";
    mkdir(folder.c_str(), 0755);
    // never over another sample of the same name
    std::string to = folder + "/" + name;
    bool there = false;
    struct stat st;
    for (int i = 2; !there && stat(to.c_str(), &st) == 0; i++) {
        if (sn_same_file(from, to)) there = true;
        else to = folder + "/" + stem + " " + std::to_string(i) + end;
    }
    const bool ok = there || sn_copy_file(from, to);
    snprintf(note, size, ok ? "Added to audio/dropped: %.90s" : "Could not add %.90s", name.c_str());
    if (ok) {
        FILE *last = fopen((folder + "/.last").c_str(), "wb");
        if (last) {
            fputs(to.substr(to.find_last_of('/') + 1).c_str(), last);
            fclose(last);
        }
    }
    return ok;
}
