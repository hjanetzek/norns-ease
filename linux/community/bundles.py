#!/usr/bin/env python3
"""The manifest of the norns-community-scripts and norns-community-mods bundle packages.

    python3 linux/community/bundles.py CLONES [-o linux/community/bundles.json]

CLONES: a folder with shallow clones (with submodules) of the norns community catalog
(monome/norns-community community.json, folders named by project) and of EXTRA_MODS below.
A project goes into a bundle when it is MIT or GPL licensed (a LICENSE/COPYING file at its top),
needs nothing built (no plugin code of its own, no prebuilt binaries but the ARM lib/cjson.so many
ship, which norns has built in) and carries nothing unlicensed (the nb library, submodules without
a license). The recipes (EASE's arch-builds and nura-builds) clone each at its commit, drop the
`strip` files and install mods to share/norns/mods/<folder>, scripts to share/norns/scripts/<folder>;
norns-run links them into dust/code. Patches for the off-norns fixes go with the recipes.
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
# their SuperCollider classes break sclang's class library, and with it every norns (sclang compiles
# all of dust): found by compiling all bundled .sc files together with norns' own and the plugins'.
# left out until fixed (with the reason)
BREAKS_SCLANG = {
    # its mod part (lib/mod.lua, the Fx class) is an effect for sixolet's fx mod: FxBase, no license
    "fixed-filter-banking-crisis": "needs FxBase from sixolet's fx mod, which has no license",
}
# per project: files the recipe deletes ("strip"), the bundle it goes into, fixes it needs beyond
# those found below (FIXES)
OVERRIDES = {
    "lissadron": {"fixes": ["sc_open_comment"]},
}
# what a recipe's patches fix (the "fixes" of an entry)
FIXES = {
    "port_10111": "the engine answers matron at port 10111: only norns 0 with several norns (zynthian). patch: 10111 + (10 * context.instance.index) when context.respondsTo(\\instance)",
    "osc_no_slash": "the engine sends OSC to matron with a path without '/': liblo >= 0.32 drops it (error 9908). patch: add the '/', and in the script's osc.event where it compares the path exactly",
    "home_we_sh": "a shell script uses /home/we, norns' home on a norns: patch to $HOME (norns-run's HOME is the norns home)",
    "sc_open_comment": "a .sc file ends inside a /* comment, which SuperCollider 3.14 rejects (and with it the class library of every norns): append */",
}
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
        elif p.endswith(".sh") and "/home/we" in open(p, errors="replace").read() and "home_we_sh" not in fixes:
            fixes.append("home_we_sh")
    return fixes
LICENSE_FILE = re.compile(r"^(licen[cs]e|copying)(\.(md|txt|rst))?$|^licen[cs]e[-_.]", re.I)
WANTED = {"MIT", "GPL-3.0", "GPL-2.0"}
SPDX = {"MIT": "MIT", "GPL-3.0": "GPL-3.0-or-later", "GPL-2.0": "GPL-2.0-or-later"}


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
    return "other"


def folder(name):
    return re.sub(r"[^A-Za-z0-9._-]+", "_", name.replace("'", "")).strip("_")


def repo_url(url):
    parts = url.split("github.com/", 1)[1].split("/")
    return "https://github.com/%s/%s" % (parts[0], parts[1])


def git(d, *args):
    return subprocess.run(["git", "-C", d] + list(args), capture_output=True, text=True).stdout.strip()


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
            if os.path.basename(rel) == "cjson.so":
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
    for name, url, desc in projects:
        d = os.path.join(a.clones, name)
        if name in SKIP or not os.path.isdir(os.path.join(d, ".git")):
            continue
        license, why, strip = examine(d)
        if name in BREAKS_SCLANG:
            why = why + ["breaks sclang: " + BREAKS_SCLANG[name]]
        over = OVERRIDES.get(name, {})
        strip = sorted(set(strip) | set(over.get("strip", [])))
        kind = over.get("kind") or ("mods" if os.path.exists(os.path.join(d, "lib", "mod.lua")) else "scripts")
        fixes = find_fixes(d) + [f for f in over.get("fixes", []) if f not in find_fixes(d)]
        entry = {"folder": name, "url": url, "commit": git(d, "rev-parse", "HEAD"), "license": SPDX.get(license, license),
                 "license_files": sorted(f for f in os.listdir(d) if LICENSE_FILE.match(f)), "description": desc}
        if strip:
            entry["strip"] = strip
        if fixes:
            entry["fixes"] = fixes
        if why:
            if license in WANTED:
                left_out.append({"folder": name, "kind": kind, "why": why})
            continue
        bundles[kind].append(entry)
    for k in bundles:
        bundles[k].sort(key=lambda e: e["folder"].lower())
    out = {"catalog": a.catalog, "fixes": FIXES, "scripts": bundles["scripts"], "mods": bundles["mods"],
           "left_out": sorted(left_out, key=lambda e: e["folder"].lower())}
    json.dump(out, open(a.output, "w"), indent=1)
    print("%s: %d scripts, %d mods; %d MIT/GPL projects left out" % (a.output, len(out["scripts"]), len(out["mods"]), len(left_out)))


if __name__ == "__main__":
    sys.exit(main())
