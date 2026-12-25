#!/usr/bin/env bash
# run norns on Linux: matron, crone, softcut and sclang, on the running JACK server (PipeWire's
# JACK or jackd), in the foreground until it is stopped (SIGTERM or SIGINT stops all of it).
#
#   linux/run.sh       from the repository (build first: linux/README.md); home ../norns-home
#   norns-run          installed (cmake --install); home ${XDG_DATA_HOME:-~/.local/share}/norns
#
# environment:
#   NORNS_HOME         the norns home (its dust, logs, settings)
#   NORNS_HEADLESS=1   no window: the screen goes to the shared memory only (plugin/noodles_shm.h)
#   NORNS_MIDI=virtual only norns' virtual device (matron-midi:virtual in/out), no physical ports
#   NORNS_AUTOCONNECT=0  crone and the default routes stay off the audio interface
#   NORNS_SCRIPT       a script to start with instead of the one of last time (its path, real
#                      or /home/we/...)
#   NOODLES_INSTANCE   the shared memory's instance (0)
#   NORNS_MAIDEN=0     no maiden (it starts if it is built: linux/setup-maiden.sh)
#   NORNS_MAIDEN_HOST  where maiden (port 5000) and the REPLs it uses (5555 matron, 5556 sclang)
#                      listen: 127.0.0.1, this computer only. 0.0.0.0 opens them to the network,
#                      as on a norns: maiden and the REPLs run any code and change any file there
#
# logs: <norns home>/norns.log, sclang.log and daw-bridge.log. SYSTEM > SLEEP stops it, RESTART
# starts it again. exit status 1: it could not start (the message says why).
set -u

# installed, cmake writes these in; from the repository they stay as they are
LIBEXEC_INSTALLED="@NORNS_LIBEXEC@"
SHARE_INSTALLED="@NORNS_SHARE@"
if [ "${LIBEXEC_INSTALLED#@}" = "$LIBEXEC_INSTALLED" ]; then
    BUILD="$LIBEXEC_INSTALLED" # norns, ws-wrapper, daw-bridge, maiden; bin/ the jack tools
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

for f in "$BUILD/norns" "$BUILD/ws-wrapper"; do
    [ -x "$f" ] || { echo "missing $f: build first (linux/README.md)"; exit 1; }
done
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
pgrep -u "$(id -u)" -x norns >/dev/null && { echo "norns is already running"; exit 1; }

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
trap 'stop; stop_maiden; exit 0' INT TERM
start_maiden

while :; do
    rm -f .norns-restart .norns-shutdown
    "$BUILD/ws-wrapper" "ws://$HOST:5555" stdbuf -oL -eL "$BUILD/norns" >norns.log 2>&1 &
    norns=$!
    pids+=("$norns")
    # sclang wires scsynth into crone's ports, so wait for crone
    if ! wait_for_port crone:input_5 20; then
        echo "norns did not start, see $NORNS_HOME/norns.log"
        stop
        stop_maiden
        exit 1
    fi
    # the DAW plugin's partner. wait for it: two programs joining JACK at once can fail
    if [ -x "$BUILD/daw-bridge" ]; then
        "$BUILD/daw-bridge" >daw-bridge.log 2>&1 &
        pids+=("$!")
        wait_for_port daw:out_1 10 || echo "the plugin bridge did not start, see $NORNS_HOME/daw-bridge.log"
    fi
    # sclang is built with Qt; norns needs none of its windows, and with no display Qt would abort
    QT_QPA_PLATFORM=offscreen "$BUILD/ws-wrapper" "ws://$HOST:5556" sclang -l "$NORNS_HOME/sclang_conf.yaml" -i maiden >sclang.log 2>&1 &
    pids+=("$!")
    echo "running. logs in $NORNS_HOME"

    # until the window is closed, or SYSTEM > RESTART or SLEEP leaves its marker
    restart=0
    while kill -0 "$norns" 2>/dev/null; do
        [ -e .norns-restart ] && { restart=1; break; }
        [ -e .norns-shutdown ] && break
        sleep 0.3
    done
    stop
    [ "$restart" = 1 ] || break
    echo "restarting"
done
stop_maiden
