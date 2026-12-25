/*
 * shm_test.c: Noodles' shared memory (plugin/noodles_shm.h) between matron's writer
 * (matron/src/platform/linux/remote.c) and a reader in another process: no torn frames, the
 * pixels only while someone looks, one writer per instance, readers notice a restart and a
 * Noodles that died. built and run by linux/CMakeLists.txt (ctest: shm).
 */
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include "noodles_shm.h"
#include "remote.h"

static int failures;
#define CHECK(cond, ...)                                                                                     \
    do {                                                                                                     \
        if (!(cond)) {                                                                                       \
            failures++;                                                                                      \
            fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__);                                             \
            fprintf(stderr, __VA_ARGS__);                                                                    \
            fprintf(stderr, "\n");                                                                           \
        }                                                                                                    \
    } while (0)

static uint32_t frame_pixels[64][128];

static void put_pixels(uint32_t k) {
    for (int y = 0; y < 64; y++)
        for (int x = 0; x < 128; x++) frame_pixels[y][x] = k;
    remote_frame((const unsigned char *)frame_pixels, sizeof frame_pixels[0]);
}

static void put_frame(uint32_t k) {
    put_pixels(k);
    uint8_t state[256];
    memset(state, (int)(k & 0xff), sizeof state);
    remote_state(state, sizeof state, (int)k);
}

static int attach(nshm_reader_t *r, int *restarted) {
    r->checked_ms = 0; // look now, not after the half second
    return nshm_reader_attach(r, restarted);
}

// a reader in another process that shows the screen and checks every copy it gets
static int reader_process(double seconds) {
    nshm_reader_t r;
    nshm_reader_init(&r, 0);
    int restarted;
    if (!attach(&r, &restarted)) return 2;
    static nshm_screen_t s;
    uint64_t end = nshm_now_ms() + (uint64_t)(seconds * 1000);
    unsigned copies = 0, torn = 0, frames = 0, raw_torn = 0;
    uint32_t last = 0;
    while (nshm_now_ms() < end) {
        nshm_reader_show(&r);
        if (!NSHM_READ(&r, screen, s)) continue;
        copies++;
        uint32_t k = s.pixels[0][0];
        int ok = 1;
        for (int y = 0; y < 64 && ok; y++)
            for (int x = 0; x < 128; x++)
                if (s.pixels[y][x] != k) {
                    ok = 0;
                    break;
                }
        // the window state is written apart from the pixels: it may be one frame behind them
        if (ok && k && s.style != (int)k && s.style != (int)k - 1) ok = 0;
        if (!ok) torn++;
        if (k != last) frames++, last = k;
        // the same copy without the seqlock, to show the test would see tearing
        memcpy(&s, &r.map->screen, sizeof s);
        for (int y = 1; y < 64; y++)
            if (s.pixels[y][0] != s.pixels[0][0]) {
                raw_torn++;
                break;
            }
    }
    printf("  reader: %u copies, %u frames, %u torn (without the seqlock: %u)\n", copies, frames, torn, raw_torn);
    fflush(stdout); // the child leaves with _exit
    nshm_reader_close(&r);
    return torn ? 1 : frames < 20 ? 3 : 0;
}

static void test_torn(void) {
    pid_t child = fork();
    if (child == 0) _exit(reader_process(1.5));
    usleep(100000); // the reader starts showing
    uint64_t end = nshm_now_ms() + 1700;
    for (uint32_t k = 1; nshm_now_ms() < end; k++) put_frame(k);
    int status = 0;
    waitpid(child, &status, 0);
    CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0, "reader process: exit %d (1 torn, 2 no file, 3 few frames)",
          WEXITSTATUS(status));
}

static void test_watching(void) {
    nshm_reader_t r;
    nshm_reader_init(&r, 0);
    int restarted;
    CHECK(attach(&r, &restarted), "a running Noodles");
    sleep(3); // nobody has shown the screen for longer than NSHM_WATCH_MS
    uint32_t f0 = nshm_frame(&r, &r.map->screen.h);
    for (uint32_t k = 1000; k < 1100; k++) {
        put_pixels(k);
        usleep(5000);
    }
    uint32_t f1 = nshm_frame(&r, &r.map->screen.h);
    CHECK(f1 - f0 <= 2, "nobody looks: the pixels go at most once a second (%u copies)", f1 - f0);
    static nshm_screen_t s;
    CHECK(NSHM_READ(&r, screen, s), "a copy");
    CHECK(s.pixels[0][0] != 1099, "nobody looks: the newest pixels are held back (got %u)", s.pixels[0][0]);
    nshm_reader_show(&r);
    usleep(100000); // the heartbeat thread notices the reader within its 20 ms round
    CHECK(NSHM_READ(&r, screen, s) && s.pixels[0][0] == 1099, "shown: the held-back pixels arrive (got %u)",
          s.pixels[0][0]);
    printf("  unwatched: 100 frames, %u block changes\n", f1 - f0);
    nshm_reader_close(&r);
}

static void test_blocks(void) {
    nshm_reader_t r;
    nshm_reader_init(&r, 0);
    int restarted;
    CHECK(attach(&r, &restarted), "a running Noodles");
    static nshm_home_t home;
    CHECK(NSHM_READ(&r, home, home) && strcmp(home.path, getenv("HOME")) == 0, "the home: %s", home.path);

    const char *text = "N\t1\tcutoff\nP\t3\t1\tfilter\tcutoff\n";
    remote_params(text, strlen(text));
    uint32_t f = nshm_frame(&r, &r.map->params.h);
    remote_params(text, strlen(text));
    CHECK(nshm_frame(&r, &r.map->params.h) == f, "the same list again: no change");
    static nshm_params_t p;
    CHECK(NSHM_READ(&r, params, p) && p.length == strlen(text) && memcmp(p.text, text, p.length) == 0, "the knob list");

    uint8_t level[16][16] = {{0}};
    level[2][5] = 9;
    remote_grid(16, 8, &level[0][0], 12);
    nshm_grid_t g;
    CHECK(NSHM_READ(&r, grid, g) && g.cols == 16 && g.rows == 8 && g.intensity == 12 && g.level[2][5] == 9, "the grid");

    uint8_t rings[4][64] = {{0}};
    rings[3][10] = 15;
    double turns[4] = {0, 0.25, 0.5, 0.75};
    remote_arc(&rings[0][0], 15, turns);
    nshm_arc_t a;
    CHECK(NSHM_READ(&r, arc, a) && a.plugged && a.level[3][10] == 15 && a.turn[2] == 0.5f, "the arc");

    remote_follow(16, 8000);
    nshm_follow_t fo;
    CHECK(NSHM_READ(&r, follow, fo) && fo.value[16] == 8000 && fo.seq[16] == 1, "a followed move");
    CHECK(r.map->header.features & NSHM_F_PARAMS, "features");
    nshm_reader_close(&r);
}

static void test_one_writer(const char *self) {
    pid_t child = fork();
    if (child == 0) { // a fresh process, as a second Noodles would be
        execl(self, self, "--second", (char *)NULL);
        _exit(3);
    }
    int status = 0;
    waitpid(child, &status, 0);
    CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0, "a second Noodles of the same instance is refused");
}

static void test_restart(void) {
    nshm_reader_t r;
    nshm_reader_init(&r, 0);
    int restarted;
    CHECK(attach(&r, &restarted) && restarted, "first look: a Noodles to latch onto");
    CHECK(attach(&r, &restarted) && !restarted, "the same one");
    uint32_t id = r.instance_id;
    remote_close();
    CHECK(!nshm_reader_alive(&r), "closed: gone at once");
    CHECK(!attach(&r, &restarted), "no file");
    CHECK(remote_open() == 0, "open again");
    CHECK(attach(&r, &restarted) && restarted && r.instance_id != id, "a new start is noticed");
    nshm_reader_close(&r);
}

static void test_died(void) {
    remote_close();
    pid_t child = fork();
    if (child == 0) {
        remote_open();
        pause(); // until killed
        _exit(0);
    }
    nshm_reader_t r;
    nshm_reader_init(&r, 0);
    int restarted, up = 0;
    for (int i = 0; i < 50 && !up; i++, usleep(20000)) up = attach(&r, &restarted);
    CHECK(up, "the child's Noodles");
    kill(child, SIGKILL);
    waitpid(child, NULL, 0);
    sleep(1);
    CHECK(nshm_reader_alive(&r), "a second after: not yet given up");
    usleep((NSHM_ALIVE_MS - 1000 + 300) * 1000);
    CHECK(!nshm_reader_alive(&r), "no heartbeat: gone");
    CHECK(remote_open() == 0, "a dead one's file is replaced");
    CHECK(attach(&r, &restarted) && restarted, "and the new one found");
    nshm_reader_close(&r);
}

int main(int argc, char **argv) {
    if (argc > 1 && strcmp(argv[1], "--second") == 0) return remote_open() == 0 ? 1 : 0; // locked: refused
    setvbuf(stdout, NULL, _IOLBF, 0); // nothing buffered for the forked children to print again
    char dir[] = "/tmp/noodles-shm-test.XXXXXX";
    if (!mkdtemp(dir)) return 2;
    setenv("NOODLES_SHM_DIR", dir, 1);
    unsetenv("NOODLES_INSTANCE");
    CHECK(remote_open() == 0, "open");
    printf("torn frames\n");
    test_torn();
    printf("only while shown\n");
    test_watching();
    printf("the blocks\n");
    test_blocks();
    printf("one writer\n");
    test_one_writer("/proc/self/exe");
    printf("restart\n");
    test_restart();
    printf("a Noodles that died\n");
    test_died();
    remote_close();
    rmdir(dir);
    printf(failures ? "shm_test: %d failures\n" : "shm_test: all pass\n", failures);
    return failures != 0;
}
