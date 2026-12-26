# grid_labels

A norns mod that names what each grid key does right now, for a host that shows the grid itself
(zynthian's norns widget draws the names on its virtual grid). It changes nothing for the script.

After each grid refresh (at most 10 times a second, and only when something changed) the mod asks
the running script for a short name per key and a title, and writes them to
`$XDG_RUNTIME_DIR/noodles/<NORNS_INSTANCE>.labels`.

## For a script

Set a global `grid_labels` table with a `layout` function, for example as an include:

```lua
grid_labels = {
  -- what the grid does now: a title, a name per key, and groups of keys
  layout = function(cols, rows)
    return {
      title = "REC  track 3  ALT",              -- the page, the focus, held modifiers (40 chars)
      keys = {[y] = {[x] = "rec"}},             -- 7 characters or fewer, "" or nil for nothing
      groups = {{9, 2, 15, 7, "speed"}},        -- x1, y1, x2, y2 (inclusive), a name
    }
  end,
}
```

Read your own state (page, held keys, focus), as your key handler does. It runs after a grid
refresh, at most 10 times a second, so keep it cheap.

A group frames keys that belong together and carries their name. Inside it, a key shows only what
differs: the speed group's keys say `-3` … `+3`, not `spd -3`. Groups shouldn't overlap.

Example: mlre (`lib/grid_labels_mlre.lua` in the grid-labels branch).

## Overlays

For a script that has no `grid_labels`, the mod loads `grid_labels/overlays/<script name>.lua`, a
file that returns the same table and reads the script's globals.

## The file

```
grid_labels 1 <cols> <rows>
script\t<script name>\t<script|overlay>
title\t<title>
<rows lines: cols names separated by tabs>
group\t<x1>\t<y1>\t<x2>\t<y2>\t<name>     (one per group; x, y from 1)
```

It's replaced atomically (written to `.tmp` and renamed), and removed when the script ends.

From the REPL: `grid_labels_mod.dump()` prints the current names.

## Loading it

Enable it in SYSTEM > MODS and restart. It also works when loaded at run time
(`dofile(_path.code .. "grid_labels/lib/mod.lua")`), from the next script that loads.
