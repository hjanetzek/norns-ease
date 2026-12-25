# Building and running Noodles on Linux

## Needs
Arch / CachyOS (system libraries wherever the distribution has them):

    sudo pacman -S --needed clang cmake ninja pkgconf lua53 cairo freetype2 sdl2-compat liblo \
        libsndfile curl systemd-libs libevdev glib2 avahi nng concurrentqueue \
        supercollider sc3-plugins

- JACK: PipeWire's JACK (`pipewire-jack`) or `jack2`. `jack_connect`/`jack_lsp` come from
  `jack-example-tools` if installed, otherwise the build makes its own (`build-linux/bin`).
- Not packaged, from source:
  - submodules: `git submodule update --init crone/softcut third-party/link third-party/lua-cjson third-party/readerwriterqueue`
    and `git -C third-party/link submodule update --init modules/asio-standalone`. Ableton Link 3.0.5
    needs its own asio: the system's asio 1.40 no longer has calls Link uses.
  - libmonome, in `../deps-linux/libmonome` (or `-DLIBMONOME_DIR=`), at this commit:

        git clone https://github.com/monome/libmonome.git ../deps-linux/libmonome
        git -C ../deps-linux/libmonome checkout 9055ea22fd824839be821c10f6e9b13e9d2aa3cd

    It is built into Noodles with `matron/src/platform/linux/monome_serial.c` in front of its
    udev lookup, so that the virtual grid and arc (pseudo terminals) open like real ones.
  - lua-cjson is linked into norns (`luaopen_cjson`), so the submodule, not a system module.

## Build

    CC=clang CXX=clang++ cmake -S linux -B build-linux -G Ninja && ninja -C build-linux

clang, not gcc: the sources use designated initializers that g++ rejects.

## Run

    linux/run.sh

The norns home is `../norns-home` (`NORNS_HOME=` to put it elsewhere), with the layout of
`/home/we` on a norns: `norns` links to this repository, scripts go in `dust/code`. Logs are
`norns.log`, `sclang.log` and `daw-bridge.log` there. Keys: 1 2 3 = K1-K3, Q/W A/S Z/X = E1-E3.
SYSTEM > SLEEP stops Noodles (it does not power off the PC), RESTART starts it again.

## What the plugin sees

A running Noodles publishes its screen, window state, grid, arc, the knobs' parameter list and
its home folder in `$XDG_RUNTIME_DIR/noodles/<instance>.shm` (`plugin/noodles_shm.h`: a seqlock,
blocks with their own version, the pixels only while a reader shows them). `build-linux/shm-peek
[screen.png]` prints what is there and saves the screen. The file of a Noodles that was killed stays
until the next start, which replaces it; readers go by its heartbeat. `NOODLES_INSTANCE` (0) picks
the file and the UDP port for controls (10204 + 10 * instance): room for several Noodles later.

## MIDI

All MIDI goes through JACK (`matron/src/platform/linux/device_midi_jack.inc`). Each physical MIDI
port pair in the JACK graph is a norns MIDI device: the JACK client `matron-midi` gets an input
and an output port for it and connects them, and devices come and go with the ports. PipeWire
shows every ALSA MIDI port this way; with jackd, start `a2jmidid -e` (or `jackd -X seq`) for the
hardware. norns' `virtual` device is `matron-midi:virtual in` / `virtual out`, connected to
nothing: other programs connect to it, and so does the DAW bridge (`daw:midi_out`, `daw:midi_in`).

## Tests

    ninja -C build-linux tests && ctest --test-dir build-linux

The shared memory between two processes (no torn frames), the DAW bridge's timing, the virtual grid and arc through libmonome, the virtual crow, the
window's keys, and the lua core's scenarios. `linux/tests/device_skin_test.c` still checks the
Mac layout of the buttons and is not run.

## Layout

| | |
|---|---|
| `linux/` | this build, `run.sh`, the jack tools, the tests, the script builder's installer |
| `matron/src/platform/linux/` | the desktop parts of norns: the Noodles window (`sdl_window.cc`), its panes (`vpanes.cc`), the skins, the virtual grid, arc, keys and crow, the menus (`window_menu.cc`), SETUP (`settings.cc`), HARD (`hw_norns.cc`), scripts to and from a hardware norns through its maiden (`norns_files.cc`), MIDI through JACK (`device_midi_jack.inc`), the shared memory for the plugin (`remote.c`) |
| `plugin/` | the DAW bridge (`daw_bridge.c`, `bridge_core.c`, `bridge_protocol.h`) and the plugin's side of it (`bridge_client.h`, `remote_protocol.h`, the knob strip and panels) |
| `blocks/` | the script builder in maiden (`linux/install-blocks.sh` puts it there) |
| `electra/` | the Electra One mod and preset |
| `guide/` | the manual and its pictures (still the Windows edition) |
| `vcv/` | the VCV Rack module: still Windows code |
