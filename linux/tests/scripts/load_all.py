#!/usr/bin/env python3
"""Load scripts in norns' engine build, as zynthian runs it, and report how each did.

    python3 linux/tests/scripts/load_all.py --home NORNS_HOME [--manifest linux/community/bundles.json]
        [--only a,b] [--instances 4] [--settle 6] [--timeout 45] [--mods a,b] [-o results.json]

The scripts must be in NORNS_HOME/dust/code (the bundles linked there by norns-run, or copies).
norns_host starts the shared SuperCollider server and the instances (norns-run --server,
--instance N) and loads each script over the REPL; an instance takes the next script when the
last one is running or failed and has settled. Per script: running / failed / timeout, how long
its load took, the engine it asked for, the Lua errors norns logged meanwhile (its norns-N.log
from the load on) and, unless it simply runs, the end of that log. Scripts load one after the
other into the same norns, as a user switching scripts does: the previous script's cleanup errors
are charged to it, not to the next. --fresh restarts the instance before each script instead
(slower, and a matron restarted while SuperCollider keeps its instance can see crossed poll
reports: poll.lua "table index is nil").
"""
import argparse, glob, json, os, re, sys, time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "python"))
from norns_host.host import NornsHost  # noqa: E402

ERROR = re.compile(r"^(lua: |### SCRIPT ERROR|.*attempt to (call|index|perform|compare|concatenate)|.*error loading module)")
IGNORE = re.compile(r"SCRIPT ERROR: NO SCRIPT|keyboard layout|liblo error 9908")


def main_file(code, folder):
    d = os.path.join(code, folder)
    for name in (folder + ".lua", folder.replace("-", "_") + ".lua"):
        if os.path.isfile(os.path.join(d, name)):
            return os.path.join(d, name)
    tops = sorted(p for p in glob.glob(os.path.join(d, "*.lua")))
    return tops[0] if tops else None


def log_size(path):
    try:
        return os.path.getsize(path)
    except OSError:
        return 0


def log_since(path, offset):
    try:
        with open(path, errors="replace") as f:
            f.seek(offset)
            return f.read()
    except OSError:
        return ""


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--home", required=True)
    ap.add_argument("--manifest", default=os.path.join(os.path.dirname(__file__), "..", "..", "community", "bundles.json"))
    ap.add_argument("--only", default="")
    ap.add_argument("--instances", type=int, default=4)
    ap.add_argument("--settle", type=float, default=6.0, help="seconds after running/failed before the log is read")
    ap.add_argument("--timeout", type=float, default=45.0)
    ap.add_argument("--fresh", action="store_true", help="restart the instance before each script")
    ap.add_argument("--on", type=int, default=None, help="load every script into this norns only (the others run idle)")
    ap.add_argument("--meter", default=None, help="a file of '<monotonic s> rms1 .. rms8' lines (SuperCollider's outputs, e.g. "
                    "linux/tests/scripts/jrms.c): each result gets the loudest level per output pair while the script settled")
    ap.add_argument("--mods", default=None, help="the mods each norns loads, \"a,b\" (NORNS_MODS; \"\" none); default: the home's system.mods")
    ap.add_argument("-o", "--output", default="load_all.json")
    a = ap.parse_args()
    home = os.path.abspath(a.home)
    code = os.path.join(home, "dust", "code")
    if a.only:
        folders = a.only.split(",")
    else:
        folders = [e["folder"] for e in json.load(open(a.manifest))["scripts"]]
    queue = []
    results = {}
    for f in folders:
        m = main_file(code, f)
        if m:
            queue.append((f, m))
        else:
            results[f] = {"result": "missing", "note": "no %s in dust/code" % f}

    if a.on is not None:
        a.instances = max(a.instances, a.on + 1)
    host = NornsHost(home, max_instances=a.instances)
    mods = None if a.mods is None else [m for m in a.mods.split(",") if m]
    insts = [host.start(n, mods=mods) for n in range(a.instances)]
    if a.on is not None:
        insts = [i for i in insts if i.n == a.on]
    busy = {}  # n -> dict(folder, path, t0, offset, done_t)
    fresh = {}  # n -> the instance_id before the restart for the next script (--fresh)
    last = {}   # n -> the folder that ran last on it (its cleanup runs when the next one loads)
    t_start = time.monotonic()
    try:
        while queue or busy:
            host.poll()
            now = time.monotonic()
            for inst in insts:
                n = inst.n
                logp = os.path.join(home, "norns-%d.log" % n)
                if inst.status_text.startswith("failed"):
                    sys.exit("norns %d: %s (SuperCollider?): see %s/sclang.log" % (n, inst.status_text, home))
                job = busy.get(n)
                if job is None:
                    if queue and a.fresh and not fresh.get(n):
                        fresh[n] = inst.shm.instance_id or "none"  # the norns before the restart
                        inst.restart()
                        continue
                    if queue and a.fresh and inst.shm.instance_id in (None, fresh[n]):
                        continue  # still the old norns
                    if queue and inst.ready:
                        fresh[n] = False
                        folder, path = queue.pop(0)
                        busy[n] = dict(folder=folder, path=path, t0=now, offset=log_size(logp), done_t=None, state=None)
                        inst.load(path)
                    continue
                _, state, _ = inst.script
                if job["done_t"] is None and state in ("running", "failed") and inst.script[0] == job["path"]:
                    job["done_t"], job["state"] = now, state
                timed_out = job["done_t"] is None and now - job["t0"] > a.timeout
                if timed_out or (job["done_t"] is not None and now - job["done_t"] >= a.settle):
                    text = log_since(logp, job["offset"])
                    errors = [l for l in text.splitlines() if ERROR.match(l) and not IGNORE.search(l)]
                    cleanup = [l for l in text.splitlines() if "cleanup failed" in l]
                    if cleanup and last.get(n) in results:
                        prev = results[last[n]]
                        prev.setdefault("cleanup_errors", []).extend(cleanup)
                        if prev["result"] == "running":
                            prev["result"] = "running with errors"
                    errors = [l for l in errors if "cleanup failed" not in l]
                    engine = re.findall(r"loading engine: (\S+)", text)
                    r = {"result": "timeout" if timed_out else job["state"], "instance": n,
                         "seconds": round((job["done_t"] or now) - job["t0"], 1),
                         "engine": engine[-1] if engine else None, "errors": errors[:8]}
                    if a.meter and job["done_t"] is not None:
                        peak = [0.0] * 4
                        try:
                            for line in open(a.meter):
                                v = line.split()
                                if len(v) == 9 and job["done_t"] <= float(v[0]) <= now:
                                    for k in range(4):
                                        peak[k] = max(peak[k], float(v[1 + 2 * k]), float(v[2 + 2 * k]))
                        except OSError:
                            pass
                        r["out_rms"] = [round(x, 5) for x in peak]  # norns 0, 1, 2, 3
                    if r["result"] == "running" and errors:
                        r["result"] = "running with errors"
                    if r["result"] != "running":
                        noise = re.compile(r"^(nil|\s*$|jack_(dis)?connect: cannot|[A-Za-z_]+\t\t?[a-z]*$)")
                        r["log"] = [l for l in text.splitlines() if not noise.match(l)][-30:]
                    results[job["folder"]] = r
                    print("%-24s %-20s %5.1fs %s %s" % (job["folder"], r["result"], r["seconds"], r["engine"] or "",
                                                       (errors[0][:90] if errors else "")), flush=True)
                    del busy[n]
                    last[n] = job["folder"]
                    if timed_out:
                        inst.restart()
            time.sleep(0.1)
    finally:
        host.stop_all()
    from collections import Counter
    c = Counter(r["result"] for r in results.values())
    json.dump({"home": home, "seconds": round(time.monotonic() - t_start), "summary": dict(c), "scripts": results},
              open(a.output, "w"), indent=1, sort_keys=True)
    print("%d scripts in %ds: %s -> %s" % (len(results), time.monotonic() - t_start, dict(c), a.output))


if __name__ == "__main__":
    main()
