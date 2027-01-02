#!/usr/bin/env bash
# run norns on Linux: matron, crone, softcut and sclang, on the running JACK server (PipeWire's
# JACK or jackd), in the foreground until it is stopped (SIGTERM or SIGINT stops all of it).
#
#   linux/run.sh       from the repository (build first: linux/README.md); home ../norns-home
#   norns-run          installed (cmake --install); home ${XDG_DATA_HOME:-~/.local/share}/norns
#
# several norns sharing one SuperCollider (zynthian's chains; README "Several norns"):
#   norns-run --server        sclang and scsynth only, for NORNS_INSTANCES norns (16), and maiden
#   norns-run --instance [N]  norns N alone (matron, crone, softcut; N or NORNS_INSTANCE), on the
#                             running server. its ports are + 10 * N, its JACK clients crone-N...
#   norns-run                 both: a server for one norns, and norns 0 (the window, a desktop)
#
# environment:
#   NORNS_HOME         the norns home (its dust, logs, settings)
#   NORNS_HEADLESS=1   no window: the screen goes to the shared memory only (plugin/noodles_shm.h)
#   NORNS_MIDI=virtual only norns' virtual device (matron-midi-N:virtual in/out), no physical ports
#   NORNS_AUTOCONNECT=0  crone and the default routes stay off the audio interface
#   NORNS_SCRIPT       a script to start with instead of the one of last time (its path, real
#                      or /home/we/...)
#   NORNS_INSTANCE     which norns (0): its ports, JACK names, shared memory, log
#   NORNS_MODS         the mods this norns loads, "name1,name2" ("" none), instead of the home's
#                      dust/data/system.mods; SYSTEM > MODS then saves to system.mods.<N>
#   NORNS_INSTANCES    --server: how many norns it serves (16, the most; 1 without --server).
#                      scsynth has a stereo pair in and out for each, fixed while it runs; a slot
#                      no norns uses costs next to nothing (its synths come with its norns)
#   NORNS_AUDIO_LINKS  folders for scripts' samples: name=path[:name=path...], each linked as
#                      dust/audio/<name> (a link pointing elsewhere is moved; a real folder of
#                      that name is left alone). zynthian: capture=<my-data>/capture:...
#   NORNS_MAIDEN=0     no maiden (it starts if it is built: linux/setup-maiden.sh)
#   NORNS_MAIDEN_HOST  where maiden (port 5000) and the REPLs it uses (5555 matron, 5556 sclang)
#                      listen: 127.0.0.1, this computer only. 0.0.0.0 opens them to the network,
#                      as on a norns: maiden and the REPLs run any code and change any file there
#
# logs: <norns home>/norns-N.log and sclang.log. SYSTEM > SLEEP stops
# it, RESTART starts it again (--instance: that norns only). exit status 1: it could not start
# (the message says why).
set -u

MODE=all
case "${1:-}" in
    "") ;;
    --server) MODE=server ;;
    --instance) MODE=instance; [ -n "${2:-}" ] && NORNS_INSTANCE="$2" ;;
    *) echo "usage: $(basename "$0") [--server | --instance [N]]"; exit 2 ;;
esac
INSTANCE="${NORNS_INSTANCE:-0}"
case "$INSTANCE" in [0-9] | 1[0-5]) ;; *) echo "NORNS_INSTANCE: 0-15, not $INSTANCE"; exit 2 ;; esac
[ "$MODE" = all ] && [ "$INSTANCE" != 0 ] && { echo "norns $INSTANCE: start it with --instance, on a --server"; exit 2; }
export NORNS_INSTANCE="$INSTANCE"
SUFFIX="-$INSTANCE"
export NORNS_MARK_SUFFIX="$SUFFIX" # SYSTEM > RESTART and SLEEP: .norns-restart-N (system_cmd.cc)
if [ "$MODE" = server ]; then
    export NORNS_INSTANCES="${NORNS_INSTANCES:-16}"
    export NORNS_STARTUP_SOUND=0 # an engine's server starts in silence
else
    export NORNS_INSTANCES="${NORNS_INSTANCES:-1}"
fi

# installed, cmake writes these in; from the repository they stay as they are
LIBEXEC_INSTALLED="@NORNS_LIBEXEC@"
SHARE_INSTALLED="@NORNS_SHARE@"
if [ "${LIBEXEC_INSTALLED#@}" = "$LIBEXEC_INSTALLED" ]; then
    BUILD="$LIBEXEC_INSTALLED" # norns, ws-wrapper, maiden; bin/ the jack tools
    SHARE="$SHARE_INSTALLED"   # lua, sc, resources, update, doc, maiden
    MAIDEN="$BUILD/maiden" MAIDEN_APP="$SHARE/maiden/app" MAIDEN_SOURCES="$SHARE/maiden/sources"
    NORNS_HOME="${NORNS_HOME:-${XDG_DATA_HOME:-$HOME/.local/share}/norns}"
else
    REPO="$(cd "$(dirname "$0")/.." && pwd)"
    BUILD="${NOODLES_BUILD:-$REPO/build-linux}"
    SHARE="$REPO"
    NORNS_HOME="${NORNS_HOME:-$(dirname "$REPO")/norns-home}"
    M="${NORNS_MAIDEN_DIR:-$(dirname "$REPO")/deps-linux/maiden}" # linux/setup-maiden.sh
    MAIDEN="$M/backend/zig-out/bin/maiden" MAIDEN_APP="$M/web/build" MAIDEN_SOURCES="$M/sources"
fi
HOST="${NORNS_MAIDEN_HOST:-127.0.0.1}"

# norns-engine (no window) for a norns on a shared server, norns (the desktop build) for both
NORNS_BIN="$BUILD/norns"
[ "$MODE" = instance ] && NORNS_BIN="$BUILD/norns-engine"
for f in $([ "$MODE" = server ] || echo "$NORNS_BIN") "$BUILD/ws-wrapper"; do
    [ -x "$f" ] && continue
    if [ -z "${REPO:-}" ] && [ "$f" = "$BUILD/norns" ]; then
        # packaged: the desktop build is a package of its own
        echo "the desktop build of norns is not installed (the norns-desktop package)."
        echo "norns-run --server and norns-run --instance N run without it."
    elif [ -z "${REPO:-}" ]; then
        echo "missing $f: the norns package is incomplete"
    else
        echo "missing $f: build first (linux/README.md)"
    fi
    exit 1
done
# the system's programs wherever the distribution puts them: a host may start norns-run with a short
# PATH (zynthian: no /usr/sbin, where Nura's supercollider has sclang and scsynth; sclang starts
# scsynth by name, too)
for d in /usr/local/bin /usr/bin /bin /usr/local/sbin /usr/sbin /sbin; do
    case ":$PATH:" in *":$d:"*) ;; *) PATH="$PATH:$d" ;; esac
done
export PATH
command -v sclang >/dev/null || { echo "sclang not found: install supercollider"; exit 1; }

# the norns home has the layout of /home/we on the device: norns (lua, sc, resources) and dust
mkdir -p "$NORNS_HOME"/dust/{code,audio,data}
NORNS_HOME="$(cd "$NORNS_HOME" && pwd)"
if [ "$(readlink "$NORNS_HOME/norns")" != "$SHARE" ]; then
    [ -L "$NORNS_HOME/norns" ] && rm "$NORNS_HOME/norns" # only the link, never a folder
    ln -s "$SHARE" "$NORNS_HOME/norns"
fi
# the norns release this is: scripts check it, and take a missing file for 000000
cp "$SHARE/update/version.txt" "$NORNS_HOME/version.txt"
# NORNS_AUDIO_LINKS: other folders, as dust/audio/<name>, for the scripts' file pickers
if [ -n "${NORNS_AUDIO_LINKS:-}" ]; then
    mkdir -p "$NORNS_HOME/dust/audio"
    IFS=: read -ra audio_links <<<"$NORNS_AUDIO_LINKS"
    for pair in "${audio_links[@]}"; do
        name=${pair%%=*} target=${pair#*=}
        case "$name" in "" | */* | . | ..) echo "NORNS_AUDIO_LINKS: no name in '$pair'"; continue ;; esac
        [ "$name" = "$pair" ] && { echo "NORNS_AUDIO_LINKS: no path in '$pair'"; continue; }
        link="$NORNS_HOME/dust/audio/$name"
        if [ -e "$link" ] && [ ! -L "$link" ]; then
            echo "NORNS_AUDIO_LINKS: dust/audio/$name is a folder of its own, left as it is"
        elif [ "$(readlink "$link")" != "$target" ]; then
            ln -sfn "$target" "$link"
        fi
    done
fi
# the mods and scripts that come as packages (mods/: grid_labels and the norns-community-mods
# bundle, scripts/: the norns-community-scripts bundle), linked into dust/code unless something of
# that name is there; SYSTEM > MODS turns mods on. links into them whose package went are removed
for l in "$NORNS_HOME"/dust/code/*; do
    [ -L "$l" ] || continue
    case "$(readlink "$l")" in "$SHARE"/mods/* | "$SHARE"/scripts/*) [ -e "$l" ] || rm -f "$l" ;; esac
done
for m in "$SHARE"/mods/*/ "$SHARE"/scripts/*/; do
    [ -d "$m" ] || continue
    name=$(basename "$m")
    [ -e "$NORNS_HOME/dust/code/$name" ] || [ -L "$NORNS_HOME/dust/code/$name" ] || ln -s "${m%/}" "$NORNS_HOME/dust/code/$name"
done
[ -f "$NORNS_HOME/matronrc.lua" ] || cat > "$NORNS_HOME/matronrc.lua" <<'EOF'
-- the norns window (keys and encoders: 1 2 3 and Q/W A/S Z/X on the computer keyboard), or with
-- NORNS_HEADLESS=1 no window: the screen goes to the shared memory only
if os.getenv("NORNS_HEADLESS") == "1" then
  _boot.add_io('screen:shm', {})
else
  _boot.add_io('screen:sdl', {})
end
EOF
cat > "$NORNS_HOME/sclang_conf.yaml" <<EOF
includePaths:
    - "$NORNS_HOME/norns/sc/core"
    - "$NORNS_HOME/norns/sc/engines"
    - "$NORNS_HOME/dust"
excludePaths:
    []
postInlineWarnings: false
EOF

# norns sees HOME as its home (lua/core/virtual_home.lua makes it /home/we for scripts). the
# desktop session's own files stay where they are
export XAUTHORITY="${XAUTHORITY:-$HOME/.Xauthority}"
export HOME="$NORNS_HOME"
export NORNS_PLATFORM=linux
export NORNS_HARDWARE_KEYS=1
export JACK_NO_START_SERVER=1
# the system's jack tools first, ours (build-linux/bin) if there are none
export PATH="$PATH:$BUILD/bin"
cd "$NORNS_HOME"

jack_lsp >/dev/null 2>&1 || { echo "no JACK server: start PipeWire (with pipewire-jack) or jackd"; exit 1; }
# sclang's own config marks the server: one per user
server_running() { pgrep -u "$(id -u)" -f "sclang -l $NORNS_HOME/sclang_conf.yaml" >/dev/null || pgrep -u "$(id -u)" -f "sclang -l .*/sclang_conf.yaml -i maiden" >/dev/null; }
case $MODE in
all)
    pgrep -u "$(id -u)" -x norns >/dev/null && { echo "norns is already running"; exit 1; }
    server_running && { echo "a norns server is already running (norns-run --server): start norns with --instance"; exit 1; } ;;
server)
    server_running && { echo "the norns server is already running"; exit 1; } ;;
instance)
    jack_lsp 2>/dev/null | grep -q "^crone$SUFFIX:" && { echo "norns $INSTANCE is already running"; exit 1; } ;;
esac

wait_for_port() { # port, seconds
    for _ in $(seq $(($2 * 5))); do
        jack_lsp 2>/dev/null | grep -qx "$1" && return 0
        sleep 0.2
    done
    return 1
}

pids=()
# a process and everything it started, the deepest first (ws-wrapper > sclang > scsynth)
tree() {
    local c
    for c in $(pgrep -P "$1"); do tree "$c"; done
    echo "$1"
}
stop() {
    # newest first, each with all it started
    for ((i = ${#pids[@]} - 1; i >= 0; i--)); do
        for p in $(tree "${pids[i]}"); do kill -TERM "$p" 2>/dev/null; done
    done
    for p in "${pids[@]}"; do
        for _ in $(seq 25); do kill -0 "$p" 2>/dev/null || break; sleep 0.2; done
        kill -KILL "$p" 2>/dev/null
    done
    pids=()
}
# maiden: the editor, the REPLs and the script catalog, at http://127.0.0.1:5000/maiden. it stays
# over SYSTEM > RESTART, as on a norns
maiden=
start_maiden() {
    [ "${NORNS_MAIDEN:-1}" != 0 ] && [ -x "$MAIDEN" ] && [ -f "$MAIDEN_APP/index.html" ] || return 0
    # its catalogs: the sources it builds them from, in dust/data as on a norns
    mkdir -p "$NORNS_HOME"/dust/data/{sources,catalogs}
    for f in "$MAIDEN_SOURCES"/*.json; do
        [ -e "$NORNS_HOME/dust/data/sources/$(basename "$f")" ] || cp "$f" "$NORNS_HOME/dust/data/sources/"
    done
    printf '%s\n' "sources:" "  - $NORNS_HOME/dust/data/sources/*.json" \
        "catalogOutputDir: $NORNS_HOME/dust/data/catalogs/" \
        "catalogs:" "  - $NORNS_HOME/dust/data/catalogs/*.json" \
        "dust:" "  path: $NORNS_HOME/dust/" "  code: $NORNS_HOME/dust/code/" >"$NORNS_HOME/maiden.yaml"
    # maiden listens on every address; given a listening socket (--fd) it serves that one
    python3 -c '
import os, socket, sys
host, port = sys.argv[1], int(sys.argv[2])
s = socket.socket(socket.AF_INET6 if ":" in host else socket.AF_INET)
s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
try:
    s.bind((host, port))
except OSError as e:
    sys.exit("maiden: port %d: %s" % (port, e.strerror))
s.listen(64)
os.set_inheritable(s.fileno(), True)
os.execv(sys.argv[3], sys.argv[3:] + ["--fd", str(s.fileno())])
' "$HOST" 5000 "$MAIDEN" --config "$NORNS_HOME/maiden.yaml" server --app "$MAIDEN_APP" \
        --data "$NORNS_HOME/dust/" --doc "$NORNS_HOME/norns/doc" </dev/null >maiden.log 2>&1 &
    maiden=$!
    echo "maiden: http://$([ "$HOST" = 0.0.0.0 ] && echo localhost || echo "$HOST"):5000/maiden"
}
stop_maiden() {
    [ -n "$maiden" ] || return 0
    kill -TERM "$maiden" 2>/dev/null
    for _ in $(seq 15); do kill -0 "$maiden" 2>/dev/null || break; sleep 0.2; done
    kill -KILL "$maiden" 2>/dev/null
    maiden=
}
# the shared server: sclang (with scsynth) and its REPL on 5556
start_server() {
    # SynthDef files an older SuperCollider stored (dust engines' SynthDef.store) go when the version
    # changes: 3.15 crashes on 3.14's with LocalOut in them; engines write them again when they load
    local sc_version stamp="$NORNS_HOME/.local/share/SuperCollider/norns-sc-version"
    sc_version="$(scsynth -v 2>/dev/null | head -n 1)"
    if [ -n "$sc_version" ] && [ "$(cat "$stamp" 2>/dev/null)" != "$sc_version" ]; then
        rm -f "$NORNS_HOME"/.local/share/SuperCollider/synthdefs/*.scsyndef
        mkdir -p "$(dirname "$stamp")" && printf '%s\n' "$sc_version" >"$stamp"
    fi
    # sclang is built with Qt; norns needs none of its windows, and with no display Qt would abort.
    # no display at all: scsynth's UI UGens (MouseX...) open $DISPLAY, and Xlib ends scsynth when
    # that display goes away (zynthian's UI restarting), which left norns without sound
    env -u DISPLAY -u WAYLAND_DISPLAY QT_QPA_PLATFORM=offscreen "$BUILD/ws-wrapper" "ws://$HOST:5556" sclang -l "$NORNS_HOME/sclang_conf.yaml" -i maiden >sclang.log 2>&1 &
    server=$!
    pids+=("$server")
}
# a norns on a shared server: let sclang free its engine and audio context when it goes, crashed
# or not (OSC /engine/kill, no arguments, on its port 57120 + 10 * N; matron sends it too when it
# ends cleanly)
free_engine() {
    printf '/engine/kill\0\0\0\0,\0\0\0' >"/dev/udp/127.0.0.1/$((57120 + 10 * INSTANCE))" 2>/dev/null
}

if [ "$MODE" = server ]; then
    trap 'stop; stop_maiden; exit 0' INT TERM
    start_maiden
    start_server
    echo "norns server for $NORNS_INSTANCES norns running. logs in $NORNS_HOME"
    while kill -0 "$server" 2>/dev/null; do sleep 0.5; done
    echo "the norns server stopped, see $NORNS_HOME/sclang.log"
    stop
    stop_maiden
    exit 1
fi

if [ "$MODE" = instance ]; then
    trap 'free_engine; stop; exit 0' INT TERM
else
    trap 'stop; stop_maiden; exit 0' INT TERM
    start_maiden
fi
LOG="norns$SUFFIX.log"
while :; do
    rm -f ".norns-restart$SUFFIX" ".norns-shutdown$SUFFIX"
    "$BUILD/ws-wrapper" "ws://$HOST:$((5555 + 10 * INSTANCE))" stdbuf -oL -eL "$NORNS_BIN" >"$LOG" 2>&1 &
    norns=$!
    pids+=("$norns")
    # sclang wires scsynth into crone's ports, so wait for crone
    if ! wait_for_port "crone$SUFFIX:input_5" 20; then
        echo "norns did not start, see $NORNS_HOME/$LOG"
        stop
        stop_maiden
        exit 1
    fi
    if [ "$MODE" = all ]; then
        start_server
    fi
    echo "norns $INSTANCE running. logs in $NORNS_HOME"

    # until the window is closed, or SYSTEM > RESTART or SLEEP leaves its marker
    restart=0
    while kill -0 "$norns" 2>/dev/null; do
        [ -e ".norns-restart$SUFFIX" ] && { restart=1; break; }
        [ -e ".norns-shutdown$SUFFIX" ] && break
        sleep 0.3
    done
    [ "$MODE" = instance ] && free_engine
    stop
    [ "$restart" = 1 ] || break
    echo "restarting"
done
stop_maiden
