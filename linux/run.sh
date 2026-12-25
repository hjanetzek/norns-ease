#!/usr/bin/env bash
# run Noodles on Linux: norns (matron, crone, softcut) and sclang, on the running JACK server
# (PipeWire's JACK or jackd). build first: see linux/README.md.
#
#   linux/run.sh            norns home in ../norns-home (NORNS_HOME= to put it elsewhere)
#
# logs: <norns home>/norns.log, sclang.log and daw-bridge.log. SYSTEM > SLEEP stops it, RESTART starts it again.
set -u

REPO="$(cd "$(dirname "$0")/.." && pwd)"
BUILD="${NOODLES_BUILD:-$REPO/build-linux}"
NORNS_HOME="${NORNS_HOME:-$(dirname "$REPO")/norns-home}"

for f in "$BUILD/noodles" "$BUILD/ws-wrapper"; do
    [ -x "$f" ] || { echo "missing $f: build first (linux/README.md)"; exit 1; }
done
command -v sclang >/dev/null || { echo "sclang not found: install supercollider"; exit 1; }

# the norns home has the layout of /home/we on the device: norns (this repository) and dust
mkdir -p "$NORNS_HOME"/dust/{code,audio,data}
NORNS_HOME="$(cd "$NORNS_HOME" && pwd)"
if [ "$(readlink "$NORNS_HOME/norns")" != "$REPO" ]; then
    [ -L "$NORNS_HOME/norns" ] && rm "$NORNS_HOME/norns" # only the link, never a folder
    ln -s "$REPO" "$NORNS_HOME/norns"
fi
# the norns release this is: scripts check it, and take a missing file for 000000
cp "$REPO/update/version.txt" "$NORNS_HOME/version.txt"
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
pgrep -x noodles >/dev/null && { echo "Noodles is already running"; exit 1; }

wait_for_port() { # port, seconds
    for _ in $(seq $(($2 * 5))); do
        jack_lsp 2>/dev/null | grep -qx "$1" && return 0
        sleep 0.2
    done
    return 1
}

pids=()
stop() {
    # newest first: what each wrapper runs, then the wrapper. sclang takes its scsynth along
    for ((i = ${#pids[@]} - 1; i >= 0; i--)); do
        pkill -TERM -P "${pids[i]}" 2>/dev/null
        kill -TERM "${pids[i]}" 2>/dev/null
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
    "$BUILD/ws-wrapper" ws://127.0.0.1:5555 stdbuf -oL -eL "$BUILD/noodles" >norns.log 2>&1 &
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
