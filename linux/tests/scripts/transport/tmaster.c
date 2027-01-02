// linux/tests/scripts/transport/tmaster.c: build with gcc -o tmaster tmaster.c -ljack; jack_transport as
// timebase master gets stuck in Starting after a locate while rolling (and publishes nonsense bars)
// a minimal JACK timebase master: 4/4, BBT from the frame at the tempo; stdin: master, tempo N,
// play, stop, locate FRAME, quit (as jack_transport's, for the tests)
#include <jack/jack.h>
#include <jack/transport.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static double bpm = 120;
static void timebase(jack_transport_state_t st, jack_nframes_t n, jack_position_t *p, int newpos, void *arg) {
    (void)st; (void)n; (void)newpos; (void)arg;
    double beats = p->frame / (double)p->frame_rate * bpm / 60.0;
    long b = (long)beats;
    p->valid = JackPositionBBT;
    p->beats_per_bar = 4; p->beat_type = 4; p->ticks_per_beat = 1920; p->beats_per_minute = bpm;
    p->bar = (int32_t)(b / 4) + 1; p->beat = (int32_t)(b % 4) + 1;
    p->tick = (int32_t)((beats - b) * 1920); p->bar_start_tick = 0;
}
int main(void) {
    jack_client_t *c = jack_client_open("tmaster", JackNoStartServer, NULL);
    if (!c) return 1;
    jack_activate(c);
    char line[128];
    while (fgets(line, sizeof line, stdin)) {
        if (!strncmp(line, "master", 6)) jack_set_timebase_callback(c, 0, timebase, NULL);
        else if (!strncmp(line, "tempo", 5)) bpm = atof(line + 5);
        else if (!strncmp(line, "play", 4)) jack_transport_start(c);
        else if (!strncmp(line, "stop", 4)) jack_transport_stop(c);
        else if (!strncmp(line, "locate", 6)) jack_transport_locate(c, (jack_nframes_t)atol(line + 6));
        else if (!strncmp(line, "quit", 4)) break;
    }
    jack_client_close(c);
    return 0;
}
