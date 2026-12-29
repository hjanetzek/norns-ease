# Patches for the community bundles

`<folder>/NN-<fix>.patch`: a project's patches for running in norns-ease (several norns on one
SuperCollider server, no virtual `/home/we` in SuperCollider, liblo >= 0.32, ...), as
`git diff` output relative to the project's root (applied with `patch -p1` / `git apply`, in
name order, after the manifest's `strip`). `<fix>` is one of the names in bundles.json's
`fixes` (what each is and how to patch it).

bundles.py lists them per entry as `patches`, next to the `fixes` it detects: a fix without a
patch is still to do. EASE's recipes (arch-builds, nura-builds) apply them from the same
norns-ease commit as bundles.json, so a changed patch rebuilds the bundles.

Check a patch before committing it: the SuperCollider compile check (all bundled .sc files
together with norns', sc3-plugins', PortedPlugins' and mi-UGens' classes) and, for engines, the
load test (`linux/tests/scripts/load_all.py`), with two norns for the bus / group fixes.
