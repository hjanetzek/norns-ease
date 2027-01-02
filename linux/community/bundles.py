#!/usr/bin/env python3
"""The manifest of the norns-community-scripts and norns-community-mods bundle packages.

    python3 linux/community/bundles.py CLONES [-o linux/community/bundles.json]

CLONES: a folder with shallow clones (with submodules) of the norns community catalog
(monome/norns-community community.json, folders named by project) and of EXTRA_MODS below.
A project goes into a bundle when it is MIT, GPL, Apache-2.0 or public domain (Unlicense, CC0) licensed (a LICENSE/COPYING file at its top),
needs nothing built (no plugin code of its own, no prebuilt binaries but the ARM lib/cjson.so many
ship, which norns has built in) and carries nothing unlicensed (the nb library, submodules without
a license). The recipes (EASE's arch-builds and nura-builds) clone each at its commit, drop the
`strip` files and install mods to share/norns/mods/<folder>, scripts to share/norns/scripts/<folder>;
norns-run links them into dust/code. The patches for the off-norns fixes are in patches/<folder>/
(listed per entry as `patches`; patches/README.md).
"""
import argparse, json, os, re, subprocess, sys, urllib.request

CATALOG = "https://raw.githubusercontent.com/monome/norns-community/main/community.json"
# nb voices and mods that aren't in the catalog (GitHub code search, the "n.b. et al" thread)
EXTRA_MODS = [
    "chailight/nb_txo", "dstroud/nb_midiconfig", "dwtong/nb_murder", "sixolet/doubledecker",
    "sixolet/emplaitress", "sixolet/fx_resonator", "sixolet/nb_crow", "sixolet/nb_jf",
    "sonocircuit/nb_monamie", "sonocircuit/nb_plak", "sonocircuit/nb_polyform", "sonocircuit/nb_sidFM",
    "sonocircuit/nb_tonic", "vehka/nb_fluid", "dstroud/nb_router", "dstroud/nb_polyperc",
    "entzmingerc/nb_rudiments", "sixolet/nb_wsyn", "sixolet/nb_ansible", "brokyo/nb_ex_macro_2",
    "brokyo/nb_txo_euro", "brokyo/nb_txo_lfo",
]
# ours, or packaged on their own
SKIP = {"amenbreak", "grid_labels", "portedplugins"}
# left out until fixed, with the reason: what breaks sclang's class library (and with it every
# norns: sclang compiles all of dust; found by compiling all bundled .sc files together with norns'
# own and the plugins') or other norns (found by the load test, linux/tests/scripts/load_all.py)
EXCLUDE = {
    # its mod part (lib/mod.lua, the Fx class) is an effect for sixolet's fx mod: FxBase, no license
    "fixed-filter-banking-crisis": "breaks sclang: needs FxBase from sixolet's fx mod, which has no license",
    "taweeet": "installs nornsLib into dust/code; its hooks stay and break the scripts loaded after it",
}
ENGINE_DEF = re.compile(r"^\s*Engine_([A-Za-z0-9_]+)\s*:\s*CroneEngine", re.M)
ENGINE_USE = re.compile(r"""engine\.name\s*=[^\n]*?["']([A-Za-z0-9_]+)["']""")  # also "= cond and 'X' or nil"
# prebuilt SuperCollider plugins a system package provides (supercollider-ptr-plugins): stripped,
# not a reason to leave the project out; its copy-and-restart step gets the fix plugin_copy
PACKAGED_PLUGIN = re.compile(r"(FormantTriPTR|PulsePTR|TrianglePTR)(_scsynth|_supernova)?\.so$")


def engines_defined(d):
    out = set()
    for p in walk(d):
        if p.endswith(".sc"):
            out |= set(ENGINE_DEF.findall(open(p, errors="replace").read()))
    return out


def engines_used(d):
    out = set()
    for p in walk(d):
        if p.endswith(".lua"):
            out |= set(ENGINE_USE.findall(open(p, errors="replace").read()))
    return out


def engine_providers(clones, folders):
    """engine name -> the project folder that defines it (norns' own engines aren't any project's)"""
    prov = {}
    for f in folders:
        d = os.path.join(clones, f)
        if os.path.isdir(d):
            for e in engines_defined(d):
                prov.setdefault(e, f)
    return prov
# per project: files the recipe deletes ("strip"), the bundle it goes into, fixes it needs beyond
# those found below (FIXES)
OVERRIDES = {
    "lissadron": {"fixes": ["sc_open_comment"]},
    "schicksalslied": {"fixes": ["plugin_copy"]},
    "shnthsalslied": {"fixes": ["plugin_copy"]},
    "faeng": {"fixes": ["plugin_copy", "lattice"]},
    "phonotype": {"fixes": ["sc_asint"]},
    "bline": {"fixes": ["splash_clock", "transport_sync"]},
    "bitters": {"fixes": ["plugin_copy"]},
    "splnkr": {"fixes": ["sc_rate"]},
    "nb_mxsynths": {"fixes": ["sc_rate", "nb_instance"]},
    "nb_monamie": {"fixes": ["nb_instance"]},
    "nb_smpKit": {"fixes": ["nb_instance"]},
    "nb_tonic": {"fixes": ["nb_instance"]},
    "nb_sidFM": {"fixes": ["nb_instance"]},
    "nb_plak": {"fixes": ["nb_instance"]},
    "nb_rudiments": {"fixes": ["nb_instance"]},
}
# what a recipe's patches fix (the "fixes" of an entry)
FIXES = {
    "port_10111": "the engine answers matron at port 10111: only norns 0 with several norns (zynthian). patch: 10111 + (10 * context.instance.index) when context.respondsTo(\\instance)",
    "osc_no_slash": "the engine sends OSC to matron with a path without '/': liblo >= 0.32 drops it (error 9908). patch: add the '/', and in the script's osc.event where it compares the path exactly",
    "home_we_sh": "a shell script uses /home/we, norns' home on a norns: patch to $HOME (norns-run's HOME is the norns home)",
    "jack_names": "the script connects norns' JACK ports by their names on a norns (crone:output_5, softcut:...): norns-ease names them per instance (crone-N, softcut-N). patch: the instance's names (os.getenv('NORNS_INSTANCE'), 0 if unset)",
    "sc_bus0": "the engine writes or reads bus 0 directly (Out.ar(0, ...), In.ar(0, ...)): with several norns on one SuperCollider server that is norns 0's output, so its sound lands in norns 0 whichever norns runs it. patch: context.out_b (an `out` argument set to context.out_b.index); goes away with a server per norns",
    "sc_server_group": "the engine places synths on the whole server (Synth.head/tail(server, ...)) instead of its norns' group context.xg: with a shared server it runs before / after the other norns' engines (a final stage at the server's tail processes their sound). patch: context.xg; goes away with a server per norns",
    "sc_home_we": "the engine opens files at /home/we/... in SuperCollider (samples): the virtual /home/we exists only in norns' Lua. patch: the real path, e.g. from Platform.userHomeDir or an argument the Lua side passes",
    "plugin_copy": "at its first start the script copies a SuperCollider plugin it ships (32-bit ARM) into ~/.local/share/SuperCollider/Extensions and asks for a restart; the plugin comes as a package (supercollider-ptr-plugins). patch: accept the system's plugin (/usr/share/SuperCollider/Extensions) and don't copy",
    "transport_sync": "the script runs its own step count and play flag: on norns-ease's host clock (JACK transport, zynthian's sequencer) its position and play state don't follow the transport. patch: while the source is host, play while the transport rolls (clock.host_playing) and take each step from the transport's beat (clock.get_beats)",
    "splash_clock": "the script's redraw calls clock.sleep (an animation), which needs a coroutine: the first redraw comes from the menu at the end of init, outside one (\"attempt to yield from outside a coroutine\"). patch: the animation in a clock.run of its own",
    "sc_asint": "the engine calls .asInt, which SuperCollider 3.15 deprecates without an alternative: DeprecatedError then throws and every engine command fails. patch: .asInteger (the same method, not deprecated on 3.14 either)",
    "lattice": "the script uses norns' lattice library from norns 230105 on, expecting methods (reset_phase) that norns' lattice never got; its own lib/lattice.lua has them. patch: always include its own",
    "sc_open_comment": "a .sc file ends inside a /* comment, which SuperCollider 3.14 rejects (and with it the class library of every norns): append */",
    "nb_instance": "an nb voice mod sends its OSC to sclang's port 57120 and plays on the server (Group.new(Server.default), bus 0, Crone.context): with several norns on one SuperCollider server every norns' notes land in norns 0's output. patch: send to its norns' port (57120 + 10 * NORNS_INSTANCE, 0 if unset); the SC side finds the norns from the port a message came in on ((recvPort - NetAddr.langPort) / 10), keeps groups, voices, params and buffers per norns, in its audio context (Crone.instance(N).context: its og or ig, its out_b, in_b)",
    "sc_rate": "a SynthDef gives Clip, Fold, Wrap, InRange or Schmidt at audio rate (.ar) a control-rate or constant first input, which SuperCollider 3.14 rejects (\"first input is not audio rate\", the SynthDef isn't built). patch: .kr where the result is a control, K2A.ar around the input where it must be audio",
}
NB_USE = re.compile(r"""(?:include|require)\s*\(?\s*["']nb/lib/nb["']""")
JACK_PLAIN = re.compile(r"""(?<![A-Za-z0-9_-])(crone|softcut):(output|input)_[0-9]""")
SC_BUS0 = re.compile(r"\b(Out|ReplaceOut|OffsetOut|XOut)\.ar\(\s*0\s*,|\bIn\.ar\(\s*0\s*,")
SC_SERVER = re.compile(r"Synth(?:\.new)?\.(?:head|tail)\(\s*(?:server|s|context\.server|Server\.default)\b")
SC_HOME_WE = re.compile(r'"/home/we/')
PORT = re.compile(r'NetAddr\(\s*"(?:127\.0\.0\.1|localhost)"\s*,\s*10111\s*\)|=\s*10111\b')
NOSLASH = re.compile(r'sendMsg\(\s*"([^/"#][^"]*)"')


def find_fixes(d):
    fixes = []
    for p in walk(d):
        if p.endswith(".sc"):
            t = open(p, errors="replace").read()
            if PORT.search(t) and "port_10111" not in fixes:
                fixes.append("port_10111")
            if "10111" in t and NOSLASH.search(t) and "osc_no_slash" not in fixes:
                fixes.append("osc_no_slash")
            for name, pat in (("sc_bus0", SC_BUS0), ("sc_server_group", SC_SERVER), ("sc_home_we", SC_HOME_WE)):
                if name not in fixes and pat.search(t):
                    fixes.append(name)
        elif p.endswith(".sh") and "/home/we" in open(p, errors="replace").read() and "home_we_sh" not in fixes:
            fixes.append("home_we_sh")
        if p.endswith((".lua", ".sh", ".sc")) and "jack_names" not in fixes and JACK_PLAIN.search(open(p, errors="replace").read()):
            fixes.append("jack_names")
    return fixes
LICENSE_FILE = re.compile(r"^(licen[cs]e|copying)(\.(md|txt|rst))?$|^licen[cs]e[-_.]", re.I)
WANTED = {"MIT", "GPL-3.0", "GPL-2.0", "Apache-2.0", "Unlicense", "CC0-1.0"}
SPDX = {"MIT": "MIT", "GPL-3.0": "GPL-3.0-or-later", "GPL-2.0": "GPL-2.0-or-later", "Apache-2.0": "Apache-2.0",
        "Unlicense": "Unlicense", "CC0-1.0": "CC0-1.0"}


def classify(text):
    t = re.sub(r"\s+", " ", text).lower()
    head = t[:600]  # GNU licenses by their title: the GPL's own text mentions the AGPL and LGPL
    if "affero general public license" in head:
        return "AGPL-3.0"
    if "lesser general public license" in head or "library general public license" in head:
        return "LGPL"
    if "gnu general public license" in t:
        return "GPL-3.0" if "version 3" in t else ("GPL-2.0" if "version 2" in t else "GPL")
    if "permission is hereby granted, free of charge" in t:
        return "MIT"
    if "apache license" in head and "version 2.0" in head:
        return "Apache-2.0"
    if "this is free and unencumbered software released into the public domain" in t:
        return "Unlicense"
    if "cc0" in t or "creative commons zero" in t:
        return "CC0-1.0"
    return "other"


def folder(name):
    return re.sub(r"[^A-Za-z0-9._-]+", "_", name.replace("'", "")).strip("_")


def repo_url(url):
    parts = url.split("github.com/", 1)[1].split("/")
    return "https://github.com/%s/%s" % (parts[0], parts[1])


def git(d, *args):
    return subprocess.run(["git", "-C", d] + list(args), capture_output=True, text=True).stdout.strip()


def upstream_commit(d):
    """The commit of the clone's upstream branch (origin/HEAD): what the recipes can download. A local
    commit (a branch of ours checked out) isn't on GitHub, and the files examined are the working
    tree's, so that must be the upstream commit too"""
    up = git(d, "rev-parse", "--verify", "-q", "refs/remotes/origin/HEAD") or git(d, "rev-parse", "HEAD")
    head = git(d, "rev-parse", "HEAD")
    if head != up:
        sys.stderr.write("warning: %s is checked out at %s, not its upstream %s: check it out (git checkout %s)\n"
                         % (d, head[:8], up[:8], up[:8]))
    return up


def walk(d):
    for base, dirs, files in os.walk(d):
        dirs[:] = [x for x in dirs if x != ".git"]
        for f in files:
            yield os.path.join(base, f)


def has_license(d):
    return any(LICENSE_FILE.match(f) for f in os.listdir(d))


def examine(d):
    """(license, [reasons it can't go in], [files to strip])"""
    lic_files = [f for f in os.listdir(d) if LICENSE_FILE.match(f)]
    lics = {classify(open(os.path.join(d, f), errors="replace").read()) for f in lic_files}
    license = "+".join(sorted(lics)) if lics else "none"
    why, strip = [], []
    if license not in WANTED:
        why.append("license: " + license)
    for p in walk(d):
        rel = os.path.relpath(p, d)
        if rel.endswith((".c", ".cpp", ".cc")):
            why.append("native code")
            break
        try:
            with open(p, "rb") as fh:
                elf = fh.read(4) == b"\x7fELF"
        except OSError:
            continue
        if elf:
            if os.path.basename(rel) == "cjson.so" or PACKAGED_PLUGIN.search(rel):
                strip.append(rel)
            else:
                why.append("binary " + rel)
    subs = git(d, "config", "-f", ".gitmodules", "--get-regexp", "path").splitlines()
    for s in [l.split()[1] for l in subs if " " in l]:
        sd = os.path.join(d, s)
        if os.path.basename(s) == "nb":
            why.append("embeds nb (no license)")
        elif os.path.isdir(sd) and not has_license(sd):
            why.append("submodule %s without a license" % s)
    if os.path.isdir(os.path.join(d, "lib", "nb")) and "embeds nb (no license)" not in why:
        why.append("embeds nb (no license)")
    elif "embeds nb (no license)" not in why:
        for p in walk(d):
            if p.endswith(".lua") and NB_USE.search(open(p, errors="replace").read()):
                why.append("needs nb in dust/code (no license)")
                break
    return license, sorted(set(why)), sorted(strip)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("clones")
    ap.add_argument("-o", "--output", default=os.path.join(os.path.dirname(__file__), "bundles.json"))
    ap.add_argument("--catalog", default=CATALOG)
    a = ap.parse_args()
    if os.path.exists(a.catalog):
        entries = json.load(open(a.catalog))["entries"]
    else:
        entries = json.load(urllib.request.urlopen(a.catalog))["entries"]
    projects = [(folder(e["project_name"]), repo_url(e["project_url"]), e.get("description", "")) for e in entries]
    known = {p[0] for p in projects}
    projects += [(r.split("/")[1], "https://github.com/" + r, "") for r in EXTRA_MODS if r.split("/")[1] not in known]
    bundles = {"scripts": [], "mods": []}
    left_out = []
    providers = engine_providers(a.clones, [p[0] for p in projects])
    candidates = []
    for name, url, desc in projects:
        d = os.path.join(a.clones, name)
        if name in SKIP or not os.path.isdir(os.path.join(d, ".git")):
            continue
        license, why, strip = examine(d)
        if name in EXCLUDE:
            why = why + [EXCLUDE[name]]
        over = OVERRIDES.get(name, {})
        strip = sorted(set(strip) | set(over.get("strip", [])))
        kind = over.get("kind") or ("mods" if os.path.exists(os.path.join(d, "lib", "mod.lua")) else "scripts")
        fixes = find_fixes(d) + [f for f in over.get("fixes", []) if f not in find_fixes(d)]
        entry = {"folder": name, "url": url, "commit": upstream_commit(d), "license": SPDX.get(license, license),
                 "license_files": sorted(f for f in os.listdir(d) if LICENSE_FILE.match(f)), "description": desc}
        if strip:
            entry["strip"] = strip
        if fixes:
            entry["fixes"] = fixes
        pdir = os.path.join(os.path.dirname(os.path.abspath(__file__)), "patches", name)
        if os.path.isdir(pdir):
            patches = sorted(f for f in os.listdir(pdir) if f.endswith(".patch"))
            if patches:
                entry["patches"] = ["patches/%s/%s" % (name, f) for f in patches]
        if why:
            if license in WANTED:
                left_out.append({"folder": name, "kind": kind, "why": why})
            continue
        candidates.append((kind, entry, engines_used(d) - engines_defined(d)))
    # engines from other projects (engine.name = "Ash" of the project ash): only with that project
    # in a bundle; otherwise the script fails with "missing <engine>". repeated, as leaving one out
    # can take the engine of another away
    while True:
        bundled = {e["folder"] for _, e, _ in candidates}
        keep = []
        for kind, entry, used in candidates:
            missing = sorted("%s (%s)" % (u, providers[u]) for u in used if u in providers and providers[u] not in bundled)
            if missing:
                left_out.append({"folder": entry["folder"], "kind": kind,
                                 "why": ["needs the engine of a project that isn't bundled: " + ", ".join(missing)]})
            else:
                if used & set(providers):
                    entry["engines_from"] = sorted({providers[u] for u in used if u in providers})
                keep.append((kind, entry, used))
        if len(keep) == len(candidates):
            break
        candidates = keep
    for kind, entry, _ in candidates:
        bundles[kind].append(entry)
    for k in bundles:
        bundles[k].sort(key=lambda e: e["folder"].lower())
    # the SPDX ids a bundle's entries may carry, in the order a package's license field lists them
    licenses = [SPDX[k] for k in ("MIT", "GPL-3.0", "GPL-2.0", "Apache-2.0", "Unlicense", "CC0-1.0")]
    out = {"catalog": a.catalog, "licenses": licenses, "fixes": FIXES, "scripts": bundles["scripts"], "mods": bundles["mods"],
           "left_out": sorted(left_out, key=lambda e: e["folder"].lower())}
    json.dump(out, open(a.output, "w"), indent=1)
    print("%s: %d scripts, %d mods; %d MIT/GPL projects left out" % (a.output, len(out["scripts"]), len(out["mods"]), len(left_out)))


if __name__ == "__main__":
    sys.exit(main())
