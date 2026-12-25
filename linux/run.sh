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
#
# logs: <norns home>/norns.log, sclang.log and daw-bridge.log. SYSTEM > SLEEP stops it, RESTART
# starts it again. exit status 1: it could not start (the message says why).
set -u

# installed, cmake writes these in; from the repository they stay as they are
LIBEXEC_INSTALLED="@NORNS_LIBEXEC@"
SHARE_INSTALLED="@NORNS_SHARE@"
if [ "${LIBEXEC_INSTALLED#@}" = "$LIBEXEC_INSTALLED" ]; then
    BUILD="$LIBEXEC_INSTALLED" # norns, ws-wrapper, daw-bridge; bin/ the jack tools
    SHARE="$SHARE_INSTALLED"   # lua, sc, resources, update
    NORNS_HOME="${NORNS_HOME:-${XDG_DATA_HOME:-$HOME/.local/share}/norns}"
else
    REPO="$(cd "$(dirname "$0")/.." && pwd)"
    BUILD="${NOODLES_BUILD:-$REPO/build-linux}"
    SHARE="$REPO"
    NORNS_HOME="${NORNS_HOME:-$(dirname "$REPO")/norns-home}"
fi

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
trap 'stop; exit 0' INT TERM

while :; do
    rm -f .norns-restart .norns-shutdown
    "$BUILD/ws-wrapper" ws://127.0.0.1:5555 stdbuf -oL -eL "$BUILD/norns" >norns.log 2>&1 &
    norns=$!
    pids+=("$norns")
    # sclang wires scsynth into crone's ports, so wait for crone
    if ! wait_for_port crone:input_5 20; then
        echo "norns did not start, see $NORNS_HOME/norns.log"
        stop
        exit 1
    fi
    # the DAW plugin's partner. wait for it: two programs joining JACK at once can fail
    if [ -x "$BUILD/daw-bridge" ]; then
        "$BUILD/daw-bridge" >daw-bridge.log 2>&1 &
        pids+=("$!")
        wait_for_port daw:out_1 10 || echo "the plugin bridge did not start, see $NORNS_HOME/daw-bridge.log"
    fi
    # sclang is built with Qt; norns needs none of its windows, and with no display Qt would abort
    QT_QPA_PLATFORM=offscreen "$BUILD/ws-wrapper" ws://127.0.0.1:5556 sclang -l "$NORNS_HOME/sclang_conf.yaml" -i maiden >sclang.log 2>&1 &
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
