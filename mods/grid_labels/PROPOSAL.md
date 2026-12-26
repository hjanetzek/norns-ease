# Proposal: grid_labels, a way for norns scripts to name their grid keys

Draft, 2026-12-26.

## The problem

A grid script's layout lives only in its code and its manual. What a key does depends on the page,
held keys and the focused track. mlre's row 1 alone has five meanings per key across views and
modifiers. Learning a script means reading its manual next to the grid. Nothing on the grid side
can tell you, because norns' grid API carries LED levels only.

## The idea

A script that wants to can say what each key does *right now*:

```lua
grid_labels = {
  layout = function(cols, rows)
    return {title = "REC  track 3  ALT", keys = {[y] = {[x] = "rec"}},
            groups = {{9, 2, 15, 7, "speed"}}}     -- frames with a name; keys inside say "-3".."+3"
  end,
}
```

It's a global table, read after grid refreshes. It's optional and costs nothing when no one asks.
The script reads its own state, as its key handler does. The names change with pages and held
modifiers, so a display always shows the current layer.

A mod (`grid_labels`) asks the script after each grid refresh (at most 10 times a second, only
when something changed) and publishes the names. For scripts that don't define it, an overlay
file per script can provide it until the author adds it.

## Where it shows

- **An external display on a norns:** a Pi-based norns with HDMI (shield, fates) can show the grid
  with names next to the script. A small viewer reads the published file. The mod can also mirror
  the LED levels (by wrapping the vport's `led`/`all`/`intensity`), so the viewer draws a live
  grid without any change to matron.
- **norns on a desktop** (norns-ease): the window's virtual grid draws the names on its keys
  (done).
- **zynthian** (norns as an engine): the grid tab draws them (done in zynthian-ui's norns branch).
- **A web page:** from maiden or a companion page, for a phone or tablet next to the grid.

## What we learned from controller help elsewhere

From the DrivenByMoss controller help, which describes Push, Maschine and Jam controls live in
their simulators:
- **Live state beats a static map:** derive the names from the running state, not from the
  manual. Their audit found 10-12 differences between manual and code per controller.
- **Show the current layer only:** while a modifier is held, show what keys do with it; a key with
  no function under it shows nothing.
- **Name the action, not the state:** a toggle says what a press does ("mute", "lfo on").
- **Short names plus a title,** with longer text on demand. Seven characters, verb + object
  abbreviations ("rec", "spd +1", "clr buf", "ptn 3"), and the page and held modifiers in the title.
- **Collapse repeats:** keys that belong together are framed as a group with one name, and the
  keys inside show only what differs (done: `groups`). Long texts on demand could come later.

## The published file (version 1)

`$XDG_RUNTIME_DIR/noodles/<instance>.labels` on norns-ease. On a norns it would be a fixed path
such as `/dev/shm/grid_labels`.

```
grid_labels 1 <cols> <rows>
script\t<script name>\t<script|overlay>
title\t<title>
<rows lines of cols tab-separated names>
group\t<x1>\t<y1>\t<x2>\t<y2>\t<name>
```

Possible additions, kept compatible:
- a `levels` line per row (LED levels 0-15), for viewers on a norns without norns-ease's shared
  memory
- `desc\t<x>\t<y>\t<long text>` lines, and `row\t<y>\t<description>` lines for collapsed rows

## Status

- **The mod:** in norns-ease, `mods/grid_labels` (README.md); norns-run links it into dust/code.
- **mlre with labels:** branch `grid-labels` of a mlre clone (`lib/grid_labels_mlre.lua`,
  ~190 lines). Tested live in zynthian and in the desktop window.
- **Next:** ask mlre's author whether they'd take the labels upstream; overlays for n.kria and
  gridstep; a minimal HDMI viewer for Pi-based norns; post the proposal on lines (llllllll.co)
  for feedback.
