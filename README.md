# grid_labels

A norns mod that names what each grid key does right now, for a host that shows the grid itself
(zynthian's norns widget draws the names on its virtual grid). It changes nothing for the script.

After each grid refresh (at most 10 times a second, and only when something changed) the mod asks
the running script for a short name per key and a title, and writes them to
`$XDG_RUNTIME_DIR/noodles/<NORNS_INSTANCE>.labels`.

## For a script

Set a global `grid_labels` table, for example from your script's `init` or as an include:

```lua
grid_labels = {
  -- what key x, y does now (7 characters or fewer; "" for nothing)
  key = function(x, y, cols, rows) ... end,
  -- what the grid shows now: the page, the focused track, held modifiers (40 characters or fewer)
  title = function(cols, rows) ... end,
}
```

Read your own state (page, held keys, focus), as your key handler does. Keep it cheap: it runs for
every key after a refresh that changed something.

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
```

It's replaced atomically (written to `.tmp` and renamed), and removed when the script ends.

From the REPL: `grid_labels_mod.dump()` prints the current names.

## Loading it

Enable it in SYSTEM > MODS and restart. It also works when loaded at run time
(`dofile(_path.code .. "grid_labels/lib/mod.lua")`), from the next script that loads.
