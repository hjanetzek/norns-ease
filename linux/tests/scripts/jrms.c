// JACK RMS meter for tests: reads SuperCollider:out_1..out_8, appends "<monotonic s> r1 .. r8" to a
// file every 250 ms (RMS over that window). usage: jrms FILE [client]
#include <jack/jack.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#define N 8
static jack_port_t *in[N]; static volatile double sum[N]; static volatile long cnt;
static int process(jack_nframes_t n, void *a) {
    (void)a;
    for (int p = 0; p < N; p++) { float *b = jack_port_get_buffer(in[p], n); double s = 0; for (jack_nframes_t i = 0; i < n; i++) s += b[i] * b[i]; sum[p] += s; }
    cnt += n; return 0;
}
int main(int argc, char **argv) {
    if (argc < 2) return 2;
    const char *src = argc > 2 ? argv[2] : "SuperCollider";
    jack_client_t *c = jack_client_open("jrms", JackNoStartServer, NULL); if (!c) return 1;
    char name[64];
    for (int p = 0; p < N; p++) { snprintf(name, sizeof name, "in_%d", p + 1); in[p] = jack_port_register(c, name, JACK_DEFAULT_AUDIO_TYPE, JackPortIsInput, 0); }
    jack_set_process_callback(c, process, NULL); jack_activate(c);
    FILE *f = fopen(argv[1], "a"); if (!f) return 1;
    for (;;) {
        for (int p = 0; p < N; p++) { char from[96]; snprintf(from, sizeof from, "%s:out_%d", src, p + 1); snprintf(name, sizeof name, "jrms:in_%d", p + 1); jack_connect(c, from, name); }
        usleep(250000);
        long k = cnt; double v[N]; for (int p = 0; p < N; p++) { v[p] = k ? sqrt(sum[p] / k) : 0; sum[p] = 0; } cnt = 0;
        struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
        fprintf(f, "%.3f", ts.tv_sec + ts.tv_nsec / 1e9); for (int p = 0; p < N; p++) fprintf(f, " %.6f", v[p]); fprintf(f, "\n"); fflush(f);
    }
}
