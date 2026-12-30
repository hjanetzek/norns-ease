# Building and running Noodles on Linux

## Needs
Arch / CachyOS (system libraries wherever the distribution has them):

    sudo pacman -S --needed clang cmake ninja pkgconf lua53 cairo freetype2 sdl2-compat liblo \
        libsndfile curl systemd-libs libevdev glib2 avahi nng concurrentqueue \
        supercollider sc3-plugins

- For scripts (the norns package depends on them): `sc3-plugins` (most community engines),
  `supercollider-portedplugins` (AnalogTape & co.: amenbreak, tapedeck, ...) and `audiowaveform`
  (waveform pictures) from the AUR or EASE's repository.

- JACK: PipeWire's JACK (`pipewire-jack`) or `jack2`. `jack_connect`/`jack_lsp` come from
  `jack-example-tools` if installed, otherwise the build makes its own (`build-linux/bin`).
- Not packaged, from source:
  - submodules: `git submodule update --init crone/softcut third-party/link third-party/lua-cjson third-party/readerwriterqueue third-party/ease-mpe`
    (ease-mpe for its control surface header, `easempe_surface.h`: the grid and arc a host shows)
    and `git -C third-party/link submodule update --init modules/asio-standalone`. Ableton Link 3.0.5
    needs its own asio: the system's asio 1.40 no longer has calls Link uses.
  - libmonome, in `../deps-linux/libmonome` (or `-DLIBMONOME_DIR=`), at this commit:

        git clone https://github.com/monome/libmonome.git ../deps-linux/libmonome
        git -C ../deps-linux/libmonome checkout 9055ea22fd824839be821c10f6e9b13e9d2aa3cd

    It is built into Noodles with `matron/src/platform/linux/monome_serial.c` in front of its
    udev lookup, so that the virtual grid and arc (pseudo terminals) open like real ones.
  - lua-cjson is linked into norns (`luaopen_cjson`), so the submodule, not a system module.
- maiden (optional; the editor, REPLs and script catalog in the browser): `sudo pacman -S zig npm`,
  then `linux/setup-maiden.sh`. It builds github.com/monome/maiden at a fixed commit in
  `../deps-linux/maiden`: the server with zig, the web app with the yarn it pins (from npm, into
  `../deps-linux/yarn-<version>`). Configure again afterwards so that `cmake --install` takes it.

## Build

    CC=clang CXX=clang++ cmake -S linux -B build-linux -G Ninja && ninja -C build-linux

clang, not gcc: the sources use designated initializers that g++ rejects.

Two builds of norns, both by default:
- `norns`, the desktop: the window (SDL), its panes and menus, SETUP, HARD, zeroconf. It needs
  `sdl2-compat curl avahi` on top of the rest.
- `norns-engine`, for zynthian:
  - no window, and no SDL, curl or avahi
  - always headless; the screen, the virtual grid, arc and crow and the controls go through the
    shared memory and UDP only
  - its menus leave out SYSTEM > AUDIO (the host routes the audio) and SLEEP (the host starts and
    stops it)
  - `norns-run --instance` runs it

`-DNORNS_BUILD_DESKTOP=OFF` or `-DNORNS_BUILD_ENGINE=OFF` leaves one out: a zynthian package
needs only the engine.

## Run

    linux/run.sh

## Install

    cmake --install build-linux --prefix /usr/local    # or DESTDIR=... for a package

gives `bin/norns-run` (the launcher: `linux/run.sh` with the installed paths), `bin/norns-shm-peek`,
`lib/norns/` (norns, ws-wrapper, `bin/` the jack tools) and `share/norns/` (lua, sc,
resources). `norns-run` keeps its home in `${XDG_DATA_HOME:-~/.local/share}/norns` unless
`NORNS_HOME` says otherwise, runs in the foreground, and SIGTERM stops all of it.

## maiden

If it is built (`linux/setup-maiden.sh`), `run.sh` / `norns-run` start maiden with norns, at
http://127.0.0.1:5000/maiden (the window's MAIDEN button). It edits `dust`, runs the REPLs
(matron and sclang, through their websockets 5555 and 5556) and installs scripts from the
catalogs, as on a norns. It stays over SYSTEM > RESTART; `maiden.log` in the norns home.
It and the REPLs listen on 127.0.0.1 only: they run any code and change any file.
`NORNS_MAIDEN_HOST=0.0.0.0` opens all three to the network, as on a norns; `NORNS_MAIDEN=0` leaves
maiden out.

## As an engine (zynthian), headless

    NORNS_HEADLESS=1 NORNS_MIDI=virtual NORNS_AUTOCONNECT=0 norns-run

- `NORNS_HEADLESS=1`: no window (no SDL, no display needed); the screen goes to the shared memory
  only (matronrc's `screen:shm`), sclang runs with Qt offscreen
- `NORNS_MIDI=virtual`: norns' only MIDI device is `matron-midi-N:virtual in/out`; the physical
  ports stay with whoever owns them
- `NORNS_AUTOCONNECT=0`: crone's inputs and outputs 1-2 stay unconnected (the engine routes them);
  crone to softcut and SuperCollider stays
- `NORNS_SCRIPT=<path>`: the script to start with (instead of the one of last time)
- `NORNS_AUDIO_LINKS=name=path[:name=path...]`: folders the scripts' file pickers should see, linked
  as `dust/audio/<name>` (zynthian: its `capture` and `files`). A link pointing elsewhere is moved;
  a real folder of that name is left alone
- in the shared memory: `header.ready` (0 starting, 1 ready, 2 failed: load scripts only once it
  is 1) and the SCRIPT block (the running script's paths, and its state: none, loading until its
  init has run, running, error). `norns-shm-peek` prints both
- the controls: norns' OSC on UDP 10111 (`/remote/key n z`, `/remote/enc n delta`, `/param/<id>
  value`), or lua on matron's websocket (ws://127.0.0.1:5555)
- the virtual grid and arc, for a host that shows them: an ease-mpe control surface
  (ease-mpe's `easempe_surface.h` and `doc/CONTROL_SURFACE_PLAN.md`;
  `matron/src/platform/linux/headless_devices.cc`)
  - norns makes `$XDG_RUNTIME_DIR/ease-mpe/surface-norns-<instance>.shm` and writes the lights, the
    grid_labels mod's names, groups and title, and a heartbeat
  - a host (`ease-mpe --mode grid`) claims the file, shows the grid and arc, and writes key and ring
    events into its ring; norns' reader sleeps on the ring's futex (key to LED: under 1 ms)
  - the grid and arc are plugged in while the host is alive and offers them, at the size it asks
    for (8x8, 16x8, 16x16); 2 s without its heartbeat unplugs them
- the crow and the X/Y pad: `sn_control_t` (`plugin/remote_protocol.h`) by UDP to 10204 + 10 *
  instance. `SN_CROW_PLUG` n 1 value 1 plugs the crow in and keeps it plugged while it is said
  again (value 0, or 3 s without it, unplugs); `SN_CROW_IN` (input 1-2, millivolts), `SN_XY` (1 X,
  2 Y, 0-10000), `SN_XY_MAP`, `SN_XY_DEPTH`. The crow's state is in the CROW block, the pad's slots
  in PARAMS (`X`, `A` lines; `SN_PARAMS` asks for them again)
- the screen as drawing commands, for a host that draws it at its own size: the DLIST block
  ([display-list.md](display-list.md)); `norns_host.display` replays it on any QPainter
- a host's Python side, the package `norns_host`, installed in Python's site-packages
  (`import norns_host`; source `linux/python/norns_host`, standard library only, no threads): the
  processes (`NornsHost.start()`: a shared `--server`, a norns per
  `--instance`, restarts, pid files), the shared memory reader, a script's load over the REPL
  websocket, the parameters (PRMV) as a model, keys / encoders / crow / X/Y, ports and JACK names
  (`names`), and fakes of a norns for a host's tests (`norns_host.testing`)

The norns home is `../norns-home` (`NORNS_HOME=` to put it elsewhere), with the layout of
`/home/we` on a norns: `norns` links to this repository, scripts go in `dust/code`. Logs are
`norns-N.log` (N: the instance, 0 here) and `sclang.log` there. Keys: 1 2 3 = K1-K3, Q/W A/S Z/X = E1-E3.
SYSTEM > SLEEP stops Noodles (it does not power off the PC), RESTART starts it again.

## Several norns

Several norns share one SuperCollider (sclang and scsynth): zynthian's chains, each a norns.

    norns-run --server                        # sclang + scsynth for 16 norns (NORNS_INSTANCES), maiden
    NORNS_INSTANCE=0 norns-run --instance     # norns 0: matron, crone, softcut (one process)
    NORNS_INSTANCE=1 norns-run --instance     # norns 1 ...

(the environment of "As an engine" above goes with each `--instance`). Plain `norns-run` is both,
for norns 0 alone. Norns N:

- ports base + 10 * N: matron OSC 10111, its websocket REPL 5555, sclang 57120, matron's local
  OSC 8888, crone 9999, the remote controls 10204; the shared memory `N.shm`; the sidecar
  `/tmp/norns-sidecar-N.ipc`; the log `norns-N.log`; SYSTEM > RESTART / SLEEP that norns only
- JACK clients `crone-N`, `softcut-N`, `matron-midi-N`, `matron-clock-N`; SuperCollider's
  `out_2N+1`, `out_2N+2` go to `crone-N:input_5/6`, `crone-N:output_5/6` to its `in_2N+1`,
  `in_2N+2`
- in sclang a `CroneInstance` (`sc/core/Crone.sc`): its own audio context, engine, commands and
  polls, on its own port. Engines write to `context.out_b` and play in `context.xg`, as norns'
  do; one that writes to output 0 itself is heard in norns 0
- the clock source "host" (PARAMETERS > CLOCK > source) follows JACK transport, as its timebase
  master gives it (zynthian's sequencer): its tempo, its position (beats from bar 1 beat 1) and
  start/stop, which run a script's `clock.transport.start` / `.stop`; a locate or a loop only
  moves the beat (and `clock.sync` with it). Stopped, norns' clock runs on at that tempo
- an engine that answers its script at a fixed `NetAddr("127.0.0.1", 10111)` (amenbreak,
  dronecaster, Timber in gridstep, ...) reaches norns 0's matron, whichever norns it serves:
  such a script works in norns 0 only. sclang is shared, so this can't be redirected per norns;
  the engine has to ask its context: `10111 + (10 * context.instance.index)` (`context.instance`
  exists only here: on a norns keep 10111, e.g. `if(context.respondsTo(\instance), ...)`)
- the grids, arcs, crow and HID devices plugged in are norns 0's; the others have virtual ones
- shared: the norns home (scripts installed once; `system.state` is the last one's: start each
  with `NORNS_SCRIPT`), the sclang REPL (5556) and maiden (norns 0's REPL), and sclang itself: an
  engine that hangs it stops all of them, and a new engine needs the server started again.
  `NORNS_INSTANCES` is fixed while it runs (scsynth has a stereo pair in and out for each). A slot
  no norns uses costs next to nothing (measured: scsynth 0.5 % CPU with 1 slot, 0.7 % with 16): a
  norns' synths and buses come when it starts (`/ready`) and go, with its engine, when it stops
  (`/engine/kill`, which `norns-run --instance` also sends when its norns ends)

## What the plugin sees

A running Noodles publishes its screen, window state, grid, arc, the knobs' parameter list and
its home folder in `$XDG_RUNTIME_DIR/noodles/<instance>.shm` (`plugin/noodles_shm.h`: a seqlock,
blocks with their own version, the pixels only while a reader shows them). `build-linux/norns-shm-peek
[screen.png]` prints what is there and saves the screen. The file of a Noodles that was killed stays
until the next start, which replaces it; readers go by its heartbeat. `NORNS_INSTANCE` (0) picks
the file and the UDP port for controls (10204 + 10 * instance): see "Several norns".

## MIDI

All MIDI goes through JACK (`matron/src/platform/linux/device_midi_jack.inc`). Each physical MIDI
port pair in the JACK graph is a norns MIDI device: the JACK client `matron-midi-N` gets an input
and an output port for it and connects them, and devices come and go with the ports. PipeWire
shows every ALSA MIDI port this way; with jackd, start `a2jmidid -e` (or `jackd -X seq`) for the
hardware. norns' `virtual` device is `matron-midi-N:virtual in` / `virtual out`, connected to
nothing: other programs connect to it.

## CI and packages

`.github/workflows/ci.yml` builds and tests in an Arch container on every push and pull request.
After a push to main that passes, it dispatches `norns-release` with the commit to
hjanetzek/arch-builds and hjanetzek/nura-builds, which build the `norns` packages (Arch and Nura,
x86_64 and aarch64). Their recipes read `update/version.txt`, the submodules' commits and
libmonome's commit from the `libmonome checkout <sha>` line above: keep that line's form.

## Tests

    ninja -C build-linux tests && ctest --test-dir build-linux

The shared memory between two processes (no torn frames), the virtual grid and arc through libmonome, the virtual crow, the
window's keys, and the lua core's scenarios. `linux/tests/device_skin_test.c` still checks the
Mac layout of the buttons and is not run.

## Layout

| | |
|---|---|
| `linux/` | this build, `run.sh`, the jack tools, the tests, the script builder's installer |
| `matron/src/platform/linux/` | the desktop parts of norns: the Noodles window (`sdl_window.cc`), its panes (`vpanes.cc`), the skins, the virtual grid, arc, keys and crow, the menus (`window_menu.cc`), SETUP (`settings.cc`), HARD (`hw_norns.cc`), scripts to and from a hardware norns through its maiden (`norns_files.cc`), MIDI through JACK (`device_midi_jack.inc`), the shared memory for the plugin (`remote.c`) |
| `plugin/` | what the desktop window and a host share: the shared memory (`noodles_shm.h`), the remote controls (`remote_protocol.h`), the instance numbering (`norns_instance.h`), the knob strip and panels |
