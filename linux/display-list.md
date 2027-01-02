# The norns display list (format 1)

norns' screen as drawing commands instead of pixels, so that a host (zynthian's Qt UI, a DAW
plugin) can draw it at any size: what matron's screen draws between `screen.clear()` and
`screen.update()`, recorded as it is drawn (`matron/src/hardware/screen_dlist.cc`) and published
in the shared memory's DLIST block (`plugin/noodles_shm.h`). The Python replayer is
`linux/python/norns_host/display.py` (`decode`, `to_json`, `paint`, `render`, `read_frame`). The layout
follows anton-ctrl's display list (`docs/display-list.md` there): a header, then ops that each
carry their length, so a replayer skips what it does not know.

The 128x64 canvas stays as it was: scripts read it back (`screen.peek`, `screen.text_extents`)
and the pixel picture is still published (the SCREEN block). A list is the same picture as
drawing commands; where that cannot be exact, the frame is a bitmap.

## Layout

Little-endian. Coordinates are 32-bit floats in norns' own units: the 128 x 64 screen's pixels,
(0, 0) top left, a pixel (x, y) the square from (x, y) to (x + 1, y + 1), as cairo has it.

### Header (16 bytes)

| Offset | Type | |
| --- | --- | --- |
| 0 | `u8[2]` | magic `"ND"` |
| 2 | `u8` | format version: **1** |
| 3 | `u8` | header length (16; the ops start there) |
| 4 | `u16` | width: 128 |
| 6 | `u16` | height: 64 |
| 8 | `u32` | number of ops |
| 12 | `u16` | flags: bit 0 `BITMAP` (the frame could not be recorded: it is one `BITMAP` op of the whole canvas) |
| 14 | `u16` | reserved, 0 |

### Ops

An 8-byte head, then the payload: `u16` opcode, `u16` flags (0), `u32` payload length (a
multiple of 4). A replayer skips an opcode it does not know by its length and reads a known op
only as far as it knows it; an op running past the end ends the list.

### State

As cairo's: what `SAVE` pushes and `RESTORE` pops is all of it (level, line width, cap, join,
miter limit, antialias, operator, font, matrix). A list starts with `CLEAR` and the whole state
as it was at the clear (norns keeps its state across frames), so a replayer needs no defaults.

| Op | Code | Payload |
| --- | --- | --- |
| `SAVE` | 0x01 | - |
| `RESTORE` | 0x02 | - |
| `MATRIX` | 0x03 | `f32 xx, yx, xy, yy, x0, y0`: the user-to-canvas matrix (cairo's), absolute: what `screen.translate`/`rotate` made |
| `CLEAR` | 0x04 | - : the whole canvas transparent (black), the operator back to `OVER` |
| `LEVEL` | 0x05 | `u32` 0-15: the colour, grey `level / 15` (a replayer may map the levels to colours of its own) |
| `LINE_WIDTH` | 0x06 | `f32` |
| `LINE_CAP` | 0x07 | `u32` 0 butt, 1 round, 2 square |
| `LINE_JOIN` | 0x08 | `u32` 0 miter, 1 round, 2 bevel |
| `MITER_LIMIT` | 0x09 | `f32` |
| `ANTIALIAS` | 0x0A | `u32` 0 off (`screen.aa(0)`: hard edges), 1 on |
| `OPERATOR` | 0x0B | `u32` cairo's operator (`screen.blend_mode`): 0 clear, 1 source, 2 over, 3 in, 4 out, 5 atop, 6 dest, 7 dest over, 8 dest in, 9 dest out, 10 dest atop, 11 xor, 12 add, 14 multiply, 15 screen, 16 overlay, 17 darken, 18 lighten, 19 color dodge, 20 color burn, 21 hard light, 22 soft light, 23 difference, 24 exclusion (13 saturate and the HSL modes make the frame a bitmap) |
| `FONT` | 0x0C | `u32` face (norns' font number, 0-), `f32` size |

### Path and painting

The path in user coordinates, made absolute by the recorder (`screen.move_rel`, `line_rel`,
`curve_rel` come as `MOVE`, `LINE`, `CURVE`). `STROKE` and `FILL` paint it with the state and
clear it, as cairo's do.

| Op | Code | Payload |
| --- | --- | --- |
| `MOVE` | 0x10 | `f32 x, y` |
| `LINE` | 0x11 | `f32 x, y` |
| `CURVE` | 0x12 | `f32 x1, y1, x2, y2, x3, y3` (cubic) |
| `ARC` | 0x13 | `f32 x, y, r, a1, a2`: cairo's arc: radians, clockwise on screen from 3 o'clock, from a1 to a2 (a2 below a1 is raised by 2 pi until it is not); a line from the current point to its start if there is one |
| `RECT` | 0x14 | `f32 x, y, w, h`: a closed rectangle, the current point at (x, y) after it |
| `CLOSE` | 0x15 | - |
| `STROKE` | 0x20 | - |
| `FILL` | 0x21 | - : the non-zero winding rule |

### Text

`TEXT` (0x30): norns' text as laid out on the canvas, glyph by glyph, in the font's own glyph
indices, so a replayer that loads the same font file puts every glyph where norns does (Qt:
`QRawFont` and `QGlyphRun`).

| Type | Field | |
| --- | --- | --- |
| `f32` | size | the font size (user units) |
| `u32` | face | norns' font number |
| `u32` | n | glyphs |
| `u32` | text length | bytes of the text |
| `u32` | file length | bytes of the font file's name |
| `{u32 index, f32 x, f32 y}[n]` | glyphs | each glyph's index in the font and its origin (user coordinates, baseline) |
| `u8[]` | text | the text as the script gave it (UTF-8), for a replayer that has no font file |
| `u8[]` | file | the font file under norns' resources (`norns.ttf`, `Roboto-Bold.ttf`), padded to 4 |

Text in norns' bitmap fonts (`bmp/*.bdf`, `.pcf`) comes as a `MASK` of it drawn at 1x instead:
they have no outlines to scale.

`TEXT_INFO` (0x32) comes right before every `TEXT` and every text `MASK`: what it shows, for a host
that draws norns' text in a font of its own (the level and operator as the state has them). Such a
host draws the text from it and skips the op it names; the others draw that op and skip this one.

| Type | Field | |
| --- | --- | --- |
| `f32` | x, y | the pen position (user coordinates, baseline) |
| `f32` | size | the font size (user units) |
| `u32` | face | norns' font number, 0-based: `screen.font_face(n)` is face `n - 1` (`screen.font_face_names`) |
| `u32` | describes | the op that follows with this text: `0x30` (`TEXT`) or `0x31` (`MASK`) |
| `f32` | x bearing, y bearing, width, height, x advance | the text's extents as norns measured them (`screen.text_extents`): a replacement font can be fitted to the same box |
| `u32` | text length | bytes of the text |
| `u8[]` | text | the text as the script gave it (UTF-8), padded to 4 |

### Pixels

| Op | Code | Payload |
| --- | --- | --- |
| `MASK` | 0x31 | `f32 x, y, w, h` (canvas pixels, no matrix), `u32 pw, ph`, then `pw * ph` alpha bytes (padded to 4): painted in the level's colour with the operator, nearest neighbour |
| `BITMAP` | 0x40 | `f32 x, y, w, h` (canvas pixels, no matrix), `u32 pw, ph, format`, then the pixels: format 1, cairo's ARGB32 (premultiplied, a `u32` per pixel), rows top to bottom; drawn with `SOURCE`, nearest neighbour |
| `IMAGE` | 0x41 | an image a script drew (`screen.display_png`, `display_image`, `display_image_region`): as `BITMAP`, but `x, y, w, h` in user coordinates (through the matrix) and drawn with the state's operator, nearest neighbour |

`screen.poke` comes as a `BITMAP` of the pixels it set. A frame that cannot be recorded
exactly - one with the saturate or HSL blend modes, more than 4096 ops, more than the block holds, or drawn on before the first
`screen.clear()` (what was there is not known) - is one `BITMAP` of the whole canvas at 1x, with
the header's `BITMAP` flag; recording starts again at the next `screen.clear()`.

## In the shared memory

The DLIST block (`features` bit 8): two buffers, the newest frame in `buf[which]`, `length[which]`
bytes, `generation[which]` (counts up), with its own sequence word: the writer fills the other
buffer, then flips `which` between two increments of `seq`. A reader reads `seq` (even), `which`
and the length, copies the buffer, and keeps the copy if `seq` is still the same. A frame is
published at every `screen.update()`.
