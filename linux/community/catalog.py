#!/usr/bin/env python3
"""The catalog of norns community projects for a downloader: what each is and what it needs.

    python3 linux/community/catalog.py CLONES [-o linux/community/catalog.json]

CLONES as for bundles.py (the community catalog's projects and EXTRA_MODS, plus portedplugins and
mi-UGens for their SuperCollider classes). Per project: folder, url, commit, license, kind (script,
mod, nb voice), whether it is in a bundle (or why not), the fixes a patch needs, and `needs`:
  packages  system packages: sc3-plugins, supercollider-portedplugins, mi-ugens (from the
            SuperCollider classes its engines use), audiowaveform, aubio, sox, ffmpeg, jack_capture...
            (programs it runs)
  projects  other catalog projects it loads from dust/code (require/include of their lib, e.g. fx)
            or whose engine it runs (engine.name = "Ash": the project defining Engine_Ash)
  optional  other projects it uses only if they are installed (guarded by util.file_exists)
  build     what it builds on the user's machine on first start (go, make)
  data      URLs it downloads (wget/curl in its Lua or shell scripts)
  hardware  devices it talks to if they are there (crow, ii devices through crow): often optional
`categories`: its catalog tags merged into the sidebar list CATEGORIES (a host's browser: all of a
project's categories, or none), and `writes_code`: it writes into its own folder (downloads, saves, builds), so it needs a writable
copy rather than a read-only one. Detected from the sources; OVERRIDES corrects what can't be seen.
"""
import argparse, glob, json, os, re, sys, urllib.request

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import bundles  # noqa: E402

NORNS_SC = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "sc")
SC_CLASSLIB = "/usr/share/SuperCollider/SCClassLibrary"
SC3PLUGINS = "/usr/share/SuperCollider/Extensions/SC3plugins"

# programs a script may run (os.execute, util.os_capture, shell scripts) -> the package
TOOLS = {
    "audiowaveform": "audiowaveform", "aubioonset": "aubio", "aubiotrack": "aubio", "aubionotes": "aubio",
    "sox": "sox", "ffmpeg": "ffmpeg", "jack_capture": "jack_capture", "oggdec": "vorbis-tools",
    "lame": "lame", "flac": "flac", "rubberband": "rubberband", "curl": "curl", "wget": "wget",
    "unzip": "unzip", "python3": "python",
}
II = {"jf": "Just Friends", "wsyn": "W/", "ansible": "Ansible", "txo": "TXo", "txi": "TXi",
      "er301": "ER-301", "disting": "Disting EX", "kria": "Ansible", "crow": "crow (ii)", "wdel": "W/",
      "wtape": "W/", "fourtrack": "4track", "matrixarchate": "Matrixarchate"}
OVERRIDES = {
    "fixed-filter-banking-crisis": {"projects": ["fx"]},
}
# writes into its own folder in ways the patterns miss (found by EASE's bundle builds)
WRITES_CODE = {"paracosms", "pirate-radio", "pixels", "ppm_norns", "beets", "warmreload"}
# the sidebar of a host's script browser (zynthian's Add chain), in this order; catalog tags map onto
# them (TAG_CATEGORY), the rest are dropped (norns, lib, happyaccident, single uses)
CATEGORIES = ["synth", "sampler", "drum", "sequencer", "looper", "granulator", "audio_fx", "delay",
              "drone", "generative", "tracker", "keyboard", "midi", "grid", "arc", "crow", "jf", "w/syn",
              "nb", "mod", "utility", "art"]
TAG_CATEGORY = {t: t for t in CATEGORIES}
TAG_CATEGORY.update({"polysynth": "synth", "synthesizer": "synth", "wavetable": "synth", "additive": "synth",
                     "engine": "synth", "rompler": "sampler", "utilities": "utility", "clock": "utility",
                     "w/": "w/syn", "w": "w/syn", "softcut": "looper", "euclidean": "sequencer",
                     "randomizer": "generative", "noise": "drone", "texture": "drone", "feedback": "audio_fx"})
GUARD = re.compile(r"""file_exists\s*\(\s*_path\.code\s*\.\.\s*["']([A-Za-z0-9_.-]+)""")
DEF = re.compile(r"^\s*([A-Z][A-Za-z0-9_]*)(?:\[[a-z0-9]+\])?\s*:\s*[A-Z][A-Za-z0-9_]*\s*\{", re.M)
DEF2 = re.compile(r"^\s*([A-Z][A-Za-z0-9_]*)\s*\{", re.M)
USE = re.compile(r"\b([A-Z][A-Za-z0-9_]*)\.(ar|kr|ir|new|newClear)\b")
REQ = re.compile(r"""(?:require|include)\s*\(?\s*["']([A-Za-z0-9_.-]+)/lib/""")
CODEPATH = re.compile(r"""_path\.code\s*\.\.\s*["']([A-Za-z0-9_.-]+)/""")
URL = re.compile(r"""(?:wget|curl)[^\n"']*?(https?://[^\s"')]+)""")
RUN = re.compile(r"""(?:os\.execute|util\.os_capture|os_capture|io\.popen)\s*\(([^\n]*)""")
WRITE = re.compile(r"""io\.open\s*\(\s*_path\.code[^\n]*["']w|tab\.save\s*\([^\n]*_path\.code|(?:wget|curl|unzip|git clone|git checkout|chmod|make|go build)[^\n]*(?:_path\.code|norns\.state\.path|/home/we/dust/code)""")
CRAP = {"lib", "core", "norns", "dust", "data", "code", "audio"}


def sc_classes(paths):
    out = set()
    for p in paths:
        try:
            t = open(p, errors="replace").read()
        except OSError:
            continue
        out |= set(DEF.findall(t)) | set(DEF2.findall(t))
    return out


def files(d, *exts):
    return [p for p in bundles.walk(d) if p.endswith(exts)]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("clones")
    ap.add_argument("-o", "--output", default=os.path.join(os.path.dirname(__file__), "catalog.json"))
    ap.add_argument("--catalog", default=bundles.CATALOG)
    ap.add_argument("--bundles", default=os.path.join(os.path.dirname(__file__), "bundles.json"))
    a = ap.parse_args()
    entries = json.load(open(a.catalog))["entries"] if os.path.exists(a.catalog) else json.load(urllib.request.urlopen(a.catalog))["entries"]
    core = sc_classes(glob.glob(SC_CLASSLIB + "/**/*.sc", recursive=True)) | sc_classes(glob.glob(NORNS_SC + "/**/*.sc", recursive=True))
    sc3 = sc_classes(glob.glob(SC3PLUGINS + "/**/*.sc", recursive=True))
    ported = sc_classes(glob.glob(os.path.join(a.clones, "portedplugins", "**", "*.sc"), recursive=True))
    mi = sc_classes(glob.glob(os.path.join(a.clones, "mi-UGens", "**", "*.sc"), recursive=True))
    if not (core and sc3 and ported and mi):
        sys.exit("SuperCollider's class library, sc3-plugins, portedplugins and mi-UGens are needed for the classes")
    bundled = json.load(open(a.bundles))
    in_bundle = {e["folder"]: k for k in ("scripts", "mods") for e in bundled[k]}
    left_out = {e["folder"]: e["why"] for e in bundled["left_out"]}

    projects = [(bundles.folder(e["project_name"]), bundles.repo_url(e["project_url"]), e) for e in entries]
    known = {p[0] for p in projects}
    projects += [(r.split("/")[1], "https://github.com/" + r, {}) for r in bundles.EXTRA_MODS + ["sixolet/fx", "sixolet/nb"] if r.split("/")[1] not in known]
    folders = {p[0] for p in projects}
    providers = bundles.engine_providers(a.clones, sorted(folders))
    out = []
    for name, url, e in projects:
        d = os.path.join(a.clones, name)
        p = {"folder": name, "url": url, "description": e.get("description", ""), "author": e.get("author", ""),
             "tags": e.get("tags", []), "discussion": e.get("discussion_url", "")}
        cats = {TAG_CATEGORY[t.lower()] for t in p["tags"] if t.lower() in TAG_CATEGORY}
        p["categories"] = [c for c in CATEGORIES if c in cats]
        if not os.path.isdir(os.path.join(d, ".git")):
            p["status"] = "repository gone" if e else "not cloned"
            out.append(p)
            continue
        license, _, _ = bundles.examine(d)
        modlua = os.path.join(d, "lib", "mod.lua")
        is_mod = os.path.exists(modlua)
        kind = "script"
        if is_mod:
            kind = "nb voice" if "note_players" in open(modlua, errors="replace").read() or name.startswith("nb_") else "mod"
        p.update(commit=bundles.git(d, "rev-parse", "HEAD"), license=bundles.SPDX.get(license, license), kind=kind)
        if name in in_bundle:
            p["bundle"] = "norns-community-" + in_bundle[name]
        elif name in left_out:
            p["not_bundled"] = left_out[name]
        elif license not in bundles.WANTED:
            p["not_bundled"] = ["license: " + license]
        fixes = bundles.find_fixes(d) + [f for f in bundles.OVERRIDES.get(name, {}).get("fixes", []) if f not in bundles.find_fixes(d)]
        if fixes:
            p["fixes"] = fixes
        needs = {"packages": set(), "projects": set(), "optional": set(), "build": set(), "data": set(), "hardware": set()}
        guarded = set()
        # SuperCollider classes beyond the core and the project's own
        scs = files(d, ".sc")
        own = sc_classes(scs)
        used = set()
        for f in scs:
            used |= {m[0] for m in USE.findall(open(f, errors="replace").read())}
        used -= own | core
        if used & sc3:
            needs["packages"].add("sc3-plugins")
        if used & ported - sc3:
            needs["packages"].add("supercollider-portedplugins")
        if used & mi:
            needs["packages"].add("mi-ugens")
        # Lua and shell: other projects, programs, downloads, hardware, writing into its folder
        writes = False
        for f in files(d, ".lua", ".sh", "Makefile"):
            t = open(f, errors="replace").read()
            guarded |= set(GUARD.findall(t))
            for m in REQ.findall(t) + CODEPATH.findall(t):
                if m != name and m not in CRAP and m in folders and not os.path.isdir(os.path.join(d, "lib", m)):
                    needs["projects"].add(m)
            for call in RUN.findall(t) + ([t] if f.endswith((".sh", "Makefile")) else []):
                for tool, pkg in TOOLS.items():
                    if re.search(r"(?<![A-Za-z0-9_/.-])%s\b" % re.escape(tool), call):
                        needs["packages"].add(pkg)
                if re.search(r"\bgo (build|run|install)\b", call):
                    needs["build"].add("go")
                if re.search(r"\bmake\b", call):
                    needs["build"].add("make")
            needs["data"] |= {u.rstrip(".,;") for u in URL.findall(t)}
            if re.search(r"\bcrow\.(output|input|ii|send|public)", t):
                needs["hardware"].add("crow")
            for dev in re.findall(r"crow\.ii\.([a-z0-9]+)", t):
                if dev in II:
                    needs["hardware"].add(II[dev])
            if WRITE.search(t):
                writes = True
        for e in bundles.engines_used(d) - bundles.engines_defined(d):
            if e in providers and providers[e] != name:
                needs["projects"].add(providers[e])
        needs["optional"] = {m for m in needs["projects"] if m in guarded}
        needs["projects"] -= needs["optional"]
        for k, v in OVERRIDES.get(name, {}).items():
            needs[k] |= set(v)
        needs["packages"] -= {"curl", "wget", "python"} if not needs["data"] else {"python"}
        p["needs"] = {k: sorted(v) for k, v in needs.items() if v}
        if writes or name in WRITES_CODE:
            p["writes_code"] = True
        if kind in ("mod", "nb voice") and "mod" not in p["categories"]:
            p["categories"] = [c for c in CATEGORIES if c in set(p["categories"]) | {"mod"} | ({"nb"} if kind == "nb voice" else set())]
        out.append(p)
    out.sort(key=lambda p: p["folder"].lower())
    # format 1: projects[].{folder, url, commit, license, kind, description, author, tags, categories,
    # bundle / not_bundled, fixes, writes_code, needs{packages, projects, optional, build, data,
    # hardware}}: fields are added, not changed or removed, within a format
    doc = {"format": 1, "catalog": a.catalog, "categories": CATEGORIES, "fixes": bundles.FIXES, "projects": out}
    json.dump(doc, open(a.output, "w"), indent=1)
    from collections import Counter
    c = Counter()
    for p in out:
        for k, v in p.get("needs", {}).items():
            c[k] += 1
    print("%s: %d projects; with needs: %s; writes_code: %d" % (a.output, len(out), dict(c), sum(1 for p in out if p.get("writes_code"))))


if __name__ == "__main__":
    sys.exit(main())
