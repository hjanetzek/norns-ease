/*
 * Noodles: the sidecar is forked first (norns/main.cpp does the same: no threads exist yet),
 * then the window runs on the main thread (sdl_window.cc), crone and matron on a second one.
 * NORNS_HEADLESS=1: no window, crone and matron on the main thread.
 */
#include <exception>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <time.h>
#include <unistd.h>

#include <atomic>

#include "crone_main.h"
#include "event_types.h"
#include "events.h"
#include "matron_main.h"
#ifndef NORNS_ENGINE
#include "sdl_bridge.h"
#endif
#include "sidecar.h"

static int norns_argc;
static char **norns_argv;

static void crone_at_exit(void) {
    crone_stop();
}

static void *norns_thread(void *) {
    try {
        crone_main();
    } catch (const std::exception &e) {
        // no jack server: a message, not a crash report
        fprintf(stderr, "norns: cannot start audio: %s\n", e.what());
        _exit(1);
    }
    // matron_cleanup() ends with exit(): stop crone's jack clients before exit tears down the
    // objects their process callbacks use
    atexit(crone_at_exit);
    matron_main(norns_argc, norns_argv);
    matron_cleanup();
    crone_cleanup();
    sidecar_client_cleanup();
    exit(0);
    return NULL;
}

// a norns calls the script's refresh() from its screen hardware, 60 times a second; some
// scripts draw only there. one call at a time is queued, however long Lua takes over it
static std::atomic<bool> refresh_queued;

static void *refresh_run(void *) {
    pthread_setname_np(pthread_self(), "screen_refresh");
    struct timespec next;
    clock_gettime(CLOCK_MONOTONIC, &next);
    for (;;) {
        next.tv_nsec += 16666667;
        if (next.tv_nsec >= 1000000000) next.tv_sec++, next.tv_nsec -= 1000000000;
        clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &next, NULL);
        if (!refresh_queued.exchange(true)) event_post(event_data_new(EVENT_SCREEN_REFRESH));
    }
    return NULL;
}

void screen_refresh_start(void) {
    pthread_t tid;
    pthread_create(&tid, NULL, refresh_run, NULL);
}

void screen_refresh_done(void) {
    refresh_queued = false;
}

int main(int argc, char **argv) {
#ifdef NORNS_ENGINE
    // lua and matronrc see it: the shared memory's screen, the menus without the computer's
    setenv("NORNS_HEADLESS", "1", 1);
    setenv("NORNS_ENGINE", "1", 1);
#endif
    // norns.log is a pipe or a file: keep it current
    setvbuf(stdout, NULL, _IOLBF, 0);
    setvbuf(stderr, NULL, _IONBF, 0);

    int sync_pipe[2];
    if (pipe(sync_pipe) == -1) {
        perror("pipe");
        return 1;
    }
    if (fork() == 0) {
        close(sync_pipe[0]);
        size_t room = strlen(argv[0]);
        strncpy(argv[0], "sidecar [noodles]", room);
        prctl(PR_SET_NAME, (unsigned long)"sidecar");
        // goes with norns. SIGKILL, not SIGHUP: a launcher (nohup, some service managers) may have
        // SIGHUP ignored, which the child inherits, and the sidecar would be left behind
        prctl(PR_SET_PDEATHSIG, SIGKILL);
        int fd = open("/dev/null", O_RDONLY);
        dup2(fd, 0);
        return sidecar_server_main(sync_pipe[1]);
    }
    close(sync_pipe[1]);
    char b;
    if (read(sync_pipe[0], &b, 1) != 1) fprintf(stderr, "noodles: the sidecar did not start\n");
    close(sync_pipe[0]);
    sidecar_client_init();

    norns_argc = argc;
    norns_argv = argv;
#ifdef NORNS_ENGINE
    // the engine build (norns-engine, for zynthian): no window, ever
    norns_thread(NULL); // ends with exit()
    return 0;
#else
    // NORNS_HEADLESS=1: no window at all (matronrc picks screen:shm); norns on this thread
    const char *headless = getenv("NORNS_HEADLESS");
    if (headless && strcmp(headless, "0") != 0) {
        norns_thread(NULL); // ends with exit()
        return 0;
    }
    sdl_bridge_init();
    pthread_t tid;
    pthread_create(&tid, NULL, norns_thread, NULL);
    sdl_bridge_run(); // until the window is closed
    exit(0);
#endif
}
