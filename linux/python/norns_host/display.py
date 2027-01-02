#!/usr/bin/python3
# -*- coding: utf-8 -*-
# ******************************************************************************
# norns' screen as a display list (linux/display-list.md):
#
#   decode(data)            -> DisplayList (header and ops; standard library)
#   to_json(data)           -> a JSON text of it (tests, debugging)
#   read_frame(path)        -> (list bytes, generation) from norns' shared memory
#                              (plugin/noodles_shm.h, the DLIST block); standard library
#   render(data, w, h, ...) -> QImage of the frame at w x h (Qt: PySide6, PyQt6 or PyQt5)
#   paint(painter, data, rect, ...)  the same onto any QPainter
#
# The replayer draws as matron's cairo does, at any size: the path ops with Qt's painter, text
# with norns' own font files (QRawFont, the recorder's glyph indices and positions), masks and
# bitmaps nearest neighbour. Unknown ops are skipped (each carries its length).
# ******************************************************************************

import json
import math
import mmap
import os
import struct

FORMAT_VERSION = 1
HEADER_MAGIC = b"ND"
FLAG_BITMAP = 1

OP_SAVE, OP_RESTORE, OP_MATRIX, OP_CLEAR = 0x01, 0x02, 0x03, 0x04
OP_LEVEL, OP_LINE_WIDTH, OP_LINE_CAP, OP_LINE_JOIN = 0x05, 0x06, 0x07, 0x08
OP_MITER_LIMIT, OP_ANTIALIAS, OP_OPERATOR, OP_FONT = 0x09, 0x0A, 0x0B, 0x0C
OP_MOVE, OP_LINE, OP_CURVE, OP_ARC, OP_RECT, OP_CLOSE = 0x10, 0x11, 0x12, 0x13, 0x14, 0x15
OP_STROKE, OP_FILL = 0x20, 0x21
OP_TEXT, OP_MASK, OP_TEXT_INFO, OP_BITMAP, OP_IMAGE = 0x30, 0x31, 0x32, 0x40, 0x41

_NAMES = {
	OP_SAVE: "save", OP_RESTORE: "restore", OP_MATRIX: "matrix", OP_CLEAR: "clear",
	OP_LEVEL: "level", OP_LINE_WIDTH: "lineWidth", OP_LINE_CAP: "lineCap", OP_LINE_JOIN: "lineJoin",
	OP_MITER_LIMIT: "miterLimit", OP_ANTIALIAS: "antialias", OP_OPERATOR: "operator", OP_FONT: "font",
	OP_MOVE: "move", OP_LINE: "line", OP_CURVE: "curve", OP_ARC: "arc", OP_RECT: "rect",
	OP_CLOSE: "close", OP_STROKE: "stroke", OP_FILL: "fill", OP_TEXT: "text", OP_MASK: "mask",
	OP_BITMAP: "bitmap", OP_TEXT_INFO: "textInfo", OP_IMAGE: "image",
}

# the payloads of the fixed-size ops: struct layout and field names
_FIXED = {
	OP_MATRIX: ("<6f", ("xx", "yx", "xy", "yy", "x0", "y0")),
	OP_LEVEL: ("<I", ("level",)),
	OP_LINE_WIDTH: ("<f", ("width",)),
	OP_LINE_CAP: ("<I", ("cap",)),
	OP_LINE_JOIN: ("<I", ("join",)),
	OP_MITER_LIMIT: ("<f", ("limit",)),
	OP_ANTIALIAS: ("<I", ("on",)),
	OP_OPERATOR: ("<I", ("operator",)),
	OP_FONT: ("<If", ("face", "size")),
	OP_MOVE: ("<2f", ("x", "y")),
	OP_LINE: ("<2f", ("x", "y")),
	OP_CURVE: ("<6f", ("x1", "y1", "x2", "y2", "x3", "y3")),
	OP_ARC: ("<5f", ("x", "y", "r", "a1", "a2")),
	OP_RECT: ("<4f", ("x", "y", "w", "h")),
}


class DisplayListError(ValueError):
	pass


class Op:
	__slots__ = ("opcode", "fields")

	def __init__(self, opcode, fields):
		self.opcode = opcode
		self.fields = fields

	@property
	def name(self):
		return _NAMES.get(self.opcode, "0x%02x" % self.opcode)


class DisplayList:
	__slots__ = ("width", "height", "flags", "ops")

	def __init__(self, width, height, flags, ops):
		self.width = width
		self.height = height
		self.flags = flags
		self.ops = ops

	@property
	def bitmap(self):
		return bool(self.flags & FLAG_BITMAP)


def _text(p):
	if len(p) < 20:
		return None
	size, face, n, text_len, file_len = struct.unpack_from("<fIIII", p, 0)
	at = 20
	if at + n * 12 + text_len + file_len > len(p):
		return None
	glyphs = [struct.unpack_from("<Iff", p, at + i * 12) for i in range(n)]
	at += n * 12
	text = p[at:at + text_len].decode("utf-8", "replace")
	at += text_len
	file = p[at:at + file_len].decode("utf-8", "replace")
	return {"size": size, "face": face, "glyphs": glyphs, "text": text, "file": file}


def _mask(p):
	if len(p) < 24:
		return None
	x, y, w, h, pw, ph = struct.unpack_from("<4f2I", p, 0)
	if pw * ph > len(p) - 24:
		return None
	return {"x": x, "y": y, "w": w, "h": h, "pixelWidth": pw, "pixelHeight": ph, "alpha": bytes(p[24:24 + pw * ph])}


def _bitmap(p):
	if len(p) < 28:
		return None
	x, y, w, h, pw, ph, fmt = struct.unpack_from("<4f3I", p, 0)
	if pw * ph * 4 > len(p) - 28:
		return None
	return {"x": x, "y": y, "w": w, "h": h, "pixelWidth": pw, "pixelHeight": ph, "format": fmt,
		"pixels": bytes(p[28:28 + pw * ph * 4])}


# TEXT_INFO: the pen position, size, face, the op it describes, extents, the text
def _text_info(p):
	if len(p) < 44:
		return None
	x, y, size, face, nxt, xb, yb, w, h, adv, n = struct.unpack_from("<3f2I5fI", p, 0)
	if n > len(p) - 44:
		return None
	return {"x": x, "y": y, "size": size, "face": face, "describes": nxt, "xBearing": xb, "yBearing": yb,
		"width": w, "height": h, "xAdvance": adv, "text": p[44:44 + n].decode("utf-8", "replace")}


def decode(data):
	"""The list in data (bytes) as a DisplayList; DisplayListError for one that is not a
	display list of a known version."""
	data = memoryview(data)
	if len(data) < 16 or bytes(data[0:2]) != HEADER_MAGIC:
		raise DisplayListError("not a norns display list")
	version, header_len = data[2], data[3]
	if version != FORMAT_VERSION:
		raise DisplayListError("display list version %d unknown" % version)
	width, height, count, flags = struct.unpack_from("<HHIH", data, 4)
	ops = []
	at = header_len
	while len(ops) < count and at + 8 <= len(data):
		opcode, _flags, length = struct.unpack_from("<HHI", data, at)
		payload = bytes(data[at + 8:at + 8 + length])
		if len(payload) < length:
			break  # runs past the end: the list ends
		at += 8 + length
		if opcode in _FIXED:
			layout, names = _FIXED[opcode]
			need = struct.calcsize(layout)
			if length < need:
				continue
			ops.append(Op(opcode, dict(zip(names, struct.unpack_from(layout, payload, 0)))))
		elif opcode in (OP_SAVE, OP_RESTORE, OP_CLEAR, OP_CLOSE, OP_STROKE, OP_FILL):
			ops.append(Op(opcode, {}))
		elif opcode == OP_TEXT:
			f = _text(payload)
			if f:
				ops.append(Op(opcode, f))
		elif opcode == OP_MASK:
			f = _mask(payload)
			if f:
				ops.append(Op(opcode, f))
		elif opcode == OP_TEXT_INFO:
			f = _text_info(payload)
			if f:
				ops.append(Op(opcode, f))
		elif opcode in (OP_BITMAP, OP_IMAGE):
			f = _bitmap(payload)
			if f:
				ops.append(Op(opcode, f))
		# else: an op of a newer format, skipped
	return DisplayList(width, height, flags, ops)


def to_json(data, indent=None):
	dl = data if isinstance(data, DisplayList) else decode(data)
	ops = []
	for op in dl.ops:
		f = dict(op.fields)
		for k in ("alpha", "pixels"):
			if k in f:
				f[k] = "%d bytes" % len(f[k])
		ops.append(dict(op=op.name, **f))
	return json.dumps({"version": FORMAT_VERSION, "width": dl.width, "height": dl.height,
		"flags": dl.flags, "count": len(dl.ops), "ops": ops}, indent=indent)


# ------------------------------------------------------------------------------ the shared memory

# plugin/noodles_shm.h (version 1 with PRMV, SCRIPT and DLIST): offsets
_SHM_FEATURES = 16
_F_DLIST = 1 << 8
_DLIST = 281760
_DLIST_SEQ = _DLIST + 16
_DLIST_BYTES = 131072
_DLIST_BUF = _DLIST + 48


def shm_path(instance=0):
	"""Where norns' shared memory is ($NOODLES_SHM_DIR, else $XDG_RUNTIME_DIR/noodles)."""
	d = os.environ.get("NOODLES_SHM_DIR")
	if not d:
		run = os.environ.get("XDG_RUNTIME_DIR")
		d = os.path.join(run, "noodles") if run else "/tmp/noodles-%d" % os.getuid()
	return os.path.join(d, "%d.shm" % instance)


def read_frame(source=None):
	"""The newest display list: (bytes, generation), (b"", 0) if there is none. source: a path,
	an mmap of the file (keep one mapped to read often), or None for instance 0's."""
	if source is None or isinstance(source, str):
		with open(source or shm_path(), "rb") as f:
			mm = mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ)
		try:
			return read_frame(mm)
		finally:
			mm.close()
	mm = source
	if len(mm) < _DLIST_BUF + 2 * _DLIST_BYTES:
		return b"", 0
	if not struct.unpack_from("<I", mm, _SHM_FEATURES)[0] & _F_DLIST:
		return b"", 0
	for _ in range(1000):
		s1 = struct.unpack_from("<I", mm, _DLIST_SEQ)[0]
		if s1 & 1:
			continue
		which, len0, len1, gen0, gen1 = struct.unpack_from("<5I", mm, _DLIST_SEQ + 4)
		which &= 1
		length = (len0, len1)[which]
		if length > _DLIST_BYTES:
			return b"", 0
		start = _DLIST_BUF + which * _DLIST_BYTES
		data = bytes(mm[start:start + length])
		if struct.unpack_from("<I", mm, _DLIST_SEQ)[0] == s1:
			return data, (gen0, gen1)[which]
	return b"", 0


# ---------------------------------------------------------------------------------------- drawing

def _qt():
	try:
		from PySide6 import QtCore, QtGui
	except ImportError:
		try:
			from PyQt6 import QtCore, QtGui
		except ImportError:
			from PyQt5 import QtCore, QtGui
	return QtCore, QtGui


def _enum(QtGui, cls, name):
	"""An enum member in either binding's style (Qt6: scoped, Qt5: flat)."""
	owner = getattr(QtGui, cls)
	for scope in ("CompositionMode", "RenderHint", "Format", "HintingPreference"):
		if hasattr(owner, scope) and hasattr(getattr(owner, scope), name):
			return getattr(getattr(owner, scope), name)
	return getattr(owner, name)


# cairo's operators -> QPainter composition modes (the recorder sends no others)
_OPERATORS = {
	0: "CompositionMode_Clear", 1: "CompositionMode_Source", 2: "CompositionMode_SourceOver",
	3: "CompositionMode_SourceIn", 4: "CompositionMode_SourceOut", 5: "CompositionMode_SourceAtop",
	6: "CompositionMode_Destination", 7: "CompositionMode_DestinationOver",
	8: "CompositionMode_DestinationIn", 9: "CompositionMode_DestinationOut",
	10: "CompositionMode_DestinationAtop", 11: "CompositionMode_Xor", 12: "CompositionMode_Plus",
	14: "CompositionMode_Multiply", 15: "CompositionMode_Screen", 16: "CompositionMode_Overlay",
	17: "CompositionMode_Darken", 18: "CompositionMode_Lighten", 19: "CompositionMode_ColorDodge",
	20: "CompositionMode_ColorBurn", 21: "CompositionMode_HardLight", 22: "CompositionMode_SoftLight",
	23: "CompositionMode_Difference", 24: "CompositionMode_Exclusion",
}

_raw_fonts = {}


def default_fonts_dir():
	"""norns' fonts: $NORNS_HOME/norns/resources, else the installed share/norns/resources."""
	home = os.environ.get("NORNS_HOME")
	for d in ([os.path.join(home, "norns", "resources")] if home else []) + [
			"/usr/share/norns/resources", "/usr/local/share/norns/resources"]:
		if os.path.isdir(d):
			return d
	return None


def _raw_font(QtGui, fonts_dir, file, size):
	key = (fonts_dir, file, round(size * 64))
	font = _raw_fonts.get(key)
	if font is None:
		path = os.path.join(fonts_dir, file) if fonts_dir and file else None
		font = QtGui.QRawFont(path, size, _enum(QtGui, "QFont", "PreferNoHinting")) if path and os.path.exists(path) else None
		if font is not None and not font.isValid():
			font = None
		_raw_fonts[key] = font
	return font


def level_colour(level):
	"""norns' grey for a level 0-15 (screen.cc's c[]): (r, g, b) 0-255."""
	v = int(round(255 * max(0, min(15, level)) / 15.0))
	return (v, v, v)


def paint(painter, data, rect=None, levels=None, antialias=None, fonts_dir=None, background=None):
	"""Draws the display list into rect (a QRectF; None: the painter's device), scaled from
	norns' 128 x 64, keeping its aspect. levels: 16 colours (QColor or text) for the levels 0-15
	(None: norns' greys). antialias: None as the script asks (screen.aa), True or False for all.
	fonts_dir: norns' resources (None: default_fonts_dir()). background: what shows where
	nothing is drawn (None: black)."""
	QtCore, QtGui = _qt()
	dl = data if isinstance(data, DisplayList) else decode(data)
	if dl.width <= 0 or dl.height <= 0:
		return
	if rect is None:
		device = painter.device()
		rect = QtCore.QRectF(0, 0, device.width() / device.devicePixelRatio(),
			device.height() / device.devicePixelRatio())
	s = min(rect.width() / dl.width, rect.height() / dl.height)
	ox = rect.x() + (rect.width() - dl.width * s) / 2
	oy = rect.y() + (rect.height() - dl.height * s) / 2
	# drawn on a layer of its own: norns' blend modes (clear, dest out...) need a transparent canvas
	dpr = painter.device().devicePixelRatio() if painter.device() else 1.0
	pw, ph = max(1, int(math.ceil(dl.width * s * dpr))), max(1, int(math.ceil(dl.height * s * dpr)))
	layer = QtGui.QImage(pw, ph, _enum(QtGui, "QImage", "Format_ARGB32_Premultiplied"))
	layer.fill(0)  # transparent
	lp = QtGui.QPainter(layer)
	_replay(QtCore, QtGui, lp, dl, pw / dl.width, levels, antialias, fonts_dir or default_fonts_dir())
	lp.end()
	target = QtCore.QRectF(ox, oy, dl.width * s, dl.height * s)
	painter.save()
	painter.fillRect(target, QtGui.QColor(background) if background is not None else QtGui.QColor(0, 0, 0))
	painter.drawImage(target, layer)
	painter.restore()


def render(data, width, height, dpr=1.0, levels=None, antialias=None, fonts_dir=None, background=None):
	"""The frame as a QImage of width x height logical pixels at dpr."""
	QtCore, QtGui = _qt()
	image = QtGui.QImage(int(math.ceil(width * dpr)), int(math.ceil(height * dpr)),
		_enum(QtGui, "QImage", "Format_ARGB32_Premultiplied"))
	image.setDevicePixelRatio(dpr)
	image.fill(QtGui.QColor(background) if background is not None else QtGui.QColor(0, 0, 0))
	painter = QtGui.QPainter(image)
	paint(painter, data, QtCore.QRectF(0, 0, width, height), levels, antialias, fonts_dir, background)
	painter.end()
	return image


class _State:
	__slots__ = ("level", "width", "cap", "join", "miter", "aa", "op", "face", "size", "matrix")

	def __init__(self):
		self.level, self.width, self.cap, self.join, self.miter = 15, 1.0, 0, 0, 10.0
		self.aa, self.op, self.face, self.size = 1, 2, 0, 8.0
		self.matrix = (1.0, 0.0, 0.0, 1.0, 0.0, 0.0)

	def copy(self):
		c = _State()
		for k in self.__slots__:
			setattr(c, k, getattr(self, k))
		return c


def _replay(QtCore, QtGui, p, dl, scale, levels, antialias, fonts_dir):
	Qt = QtCore.Qt
	colours = [QtGui.QColor(c) if c is not None else None for c in levels] if levels else None

	def colour(level):
		if colours and 0 <= level < len(colours) and colours[level] is not None:
			return colours[level]
		return QtGui.QColor(*level_colour(level))

	caps = (Qt.PenCapStyle.FlatCap, Qt.PenCapStyle.RoundCap, Qt.PenCapStyle.SquareCap) if hasattr(Qt, "PenCapStyle") \
		else (Qt.FlatCap, Qt.RoundCap, Qt.SquareCap)
	# cairo's miter join becomes a bevel past the miter limit; Qt's MiterJoin clips the miter at the
	# limit instead (a closed 2-point line, as bline draws its bars, then grows past both ends):
	# SvgMiterJoin falls back to a bevel as cairo does
	joins = (Qt.PenJoinStyle.SvgMiterJoin, Qt.PenJoinStyle.RoundJoin, Qt.PenJoinStyle.BevelJoin) if hasattr(Qt, "PenJoinStyle") \
		else (Qt.SvgMiterJoin, Qt.RoundJoin, Qt.BevelJoin)
	winding = Qt.FillRule.WindingFill if hasattr(Qt, "FillRule") else Qt.WindingFill
	aa_hint = _enum(QtGui, "QPainter", "Antialiasing")
	text_hint = _enum(QtGui, "QPainter", "TextAntialiasing")
	smooth = _enum(QtGui, "QPainter", "SmoothPixmapTransform")
	base = QtGui.QTransform.fromScale(scale, scale)

	st = _State()
	stack = []
	# (Qt's setFillRule puts a move to 0,0 into an empty path: the fill rule is set at FILL, and
	# whether the path has a current point is kept here)
	path, started = QtGui.QPainterPath(), False

	def apply():
		m = st.matrix
		p.setTransform(QtGui.QTransform(m[0], m[1], m[2], m[3], m[4], m[5]) * base)
		on = st.aa if antialias is None else antialias
		p.setRenderHint(aa_hint, bool(on))
		p.setRenderHint(text_hint, bool(on))
		mode = _OPERATORS.get(st.op)
		if mode:
			p.setCompositionMode(_enum(QtGui, "QPainter", mode))

	def canvas():  # canvas pixels (masks, bitmaps): the scale alone
		p.setTransform(base)

	apply()
	for op in dl.ops:
		o, f = op.opcode, op.fields
		if o == OP_CLEAR:
			p.save()
			p.setTransform(QtGui.QTransform())
			p.setCompositionMode(_enum(QtGui, "QPainter", "CompositionMode_Clear"))
			p.fillRect(QtCore.QRectF(0, 0, p.device().width(), p.device().height()), QtGui.QColor(0, 0, 0))
			p.restore()
			st.op = 2
			path, started = QtGui.QPainterPath(), False
			apply()
		elif o == OP_SAVE:
			stack.append(st.copy())
		elif o == OP_RESTORE:
			if stack:
				st = stack.pop()
				apply()
		elif o == OP_MATRIX:
			st.matrix = (f["xx"], f["yx"], f["xy"], f["yy"], f["x0"], f["y0"])
			apply()
		elif o == OP_LEVEL:
			st.level = f["level"]
		elif o == OP_LINE_WIDTH:
			st.width = f["width"]
		elif o == OP_LINE_CAP:
			st.cap = f["cap"]
		elif o == OP_LINE_JOIN:
			st.join = f["join"]
		elif o == OP_MITER_LIMIT:
			st.miter = f["limit"]
		elif o == OP_ANTIALIAS:
			st.aa = f["on"]
			apply()
		elif o == OP_OPERATOR:
			st.op = f["operator"]
			apply()
		elif o == OP_FONT:
			st.face, st.size = f["face"], f["size"]
		elif o == OP_MOVE:
			path.moveTo(f["x"], f["y"])
			started = True
		elif o == OP_LINE:
			if not started:
				path.moveTo(f["x"], f["y"])
			else:
				path.lineTo(f["x"], f["y"])
			started = True
		elif o == OP_CURVE:
			if not started:
				path.moveTo(f["x1"], f["y1"])
			path.cubicTo(f["x1"], f["y1"], f["x2"], f["y2"], f["x3"], f["y3"])
			started = True
		elif o == OP_ARC:
			x, y, r, a1, a2 = f["x"], f["y"], f["r"], f["a1"], f["a2"]
			while a2 < a1:
				a2 += 2 * math.pi
			sx, sy = x + r * math.cos(a1), y + r * math.sin(a1)
			if not started:
				path.moveTo(sx, sy)
			else:
				path.lineTo(sx, sy)
			started = True
			# Qt's angles go counter-clockwise on screen, cairo's clockwise
			path.arcTo(QtCore.QRectF(x - r, y - r, 2 * r, 2 * r), -math.degrees(a1), -math.degrees(a2 - a1))
		elif o == OP_RECT:
			path.addRect(QtCore.QRectF(f["x"], f["y"], f["w"], f["h"]))
			path.moveTo(f["x"], f["y"])
			started = True
		elif o == OP_CLOSE:
			path.closeSubpath()
		elif o == OP_STROKE:
			pen = QtGui.QPen(colour(st.level), st.width)
			pen.setCapStyle(caps[st.cap] if 0 <= st.cap < 3 else caps[0])
			pen.setJoinStyle(joins[st.join] if 0 <= st.join < 3 else joins[0])
			pen.setMiterLimit(st.miter / 2.0)  # Qt's limit is in half line widths
			p.strokePath(path, pen)
			path, started = QtGui.QPainterPath(), False
		elif o == OP_FILL:
			path.setFillRule(winding)
			p.fillPath(path, QtGui.QBrush(colour(st.level)))
			path, started = QtGui.QPainterPath(), False
		elif o == OP_TEXT:
			font = _raw_font(QtGui, fonts_dir, f["file"], f["size"])
			if font is not None and f["glyphs"]:
				run = QtGui.QGlyphRun()
				run.setRawFont(font)
				run.setGlyphIndexes([g[0] for g in f["glyphs"]])
				run.setPositions([QtCore.QPointF(g[1], g[2]) for g in f["glyphs"]])
				p.setPen(colour(st.level))
				p.drawGlyphRun(QtCore.QPointF(0, 0), run)
			elif f["glyphs"]:  # no font file: the text in some font, from the first glyph
				g = f["glyphs"][0]
				font = QtGui.QFont()
				font.setPixelSize(max(1, int(round(f["size"]))))
				p.setFont(font)
				p.setPen(colour(st.level))
				p.drawText(QtCore.QPointF(g[1], g[2]), f["text"])
		elif o == OP_MASK:
			w, h = f["pixelWidth"], f["pixelHeight"]
			if w <= 0 or h <= 0:
				continue
			c = colour(st.level)
			argb = bytearray(w * h * 4)
			for i, a in enumerate(f["alpha"]):  # premultiplied: the colour scaled by the alpha
				argb[i * 4:i * 4 + 4] = bytes((c.blue() * a // 255, c.green() * a // 255, c.red() * a // 255, a))
			image = QtGui.QImage(bytes(argb), w, h, w * 4, _enum(QtGui, "QImage", "Format_ARGB32_Premultiplied"))
			canvas()
			p.setRenderHint(smooth, False)
			p.drawImage(QtCore.QRectF(f["x"], f["y"], f["w"], f["h"]), image)
			apply()
		elif o == OP_BITMAP:
			w, h = f["pixelWidth"], f["pixelHeight"]
			if f["format"] != 1 or w <= 0 or h <= 0:
				continue
			image = QtGui.QImage(f["pixels"], w, h, w * 4, _enum(QtGui, "QImage", "Format_ARGB32_Premultiplied"))
			canvas()
			p.setRenderHint(smooth, False)
			p.setCompositionMode(_enum(QtGui, "QPainter", "CompositionMode_Source"))
			p.drawImage(QtCore.QRectF(f["x"], f["y"], f["w"], f["h"]), image)
			apply()
		elif o == OP_IMAGE:  # in user coordinates, with the operator (apply: the state as it is)
			w, h = f["pixelWidth"], f["pixelHeight"]
			if f["format"] != 1 or w <= 0 or h <= 0:
				continue
			image = QtGui.QImage(f["pixels"], w, h, w * 4, _enum(QtGui, "QImage", "Format_ARGB32_Premultiplied"))
			p.setRenderHint(smooth, False)
			p.drawImage(QtCore.QRectF(f["x"], f["y"], f["w"], f["h"]), image)
			apply()
		# TEXT_INFO: this replayer draws the TEXT / MASK it describes
		# anything else: an op of a newer format, skipped


if __name__ == "__main__":
	# python3 -m norns_host.display [frame.png [width height]]: the newest frame as JSON, or drawn into a PNG
	import sys
	data, gen = read_frame()
	if not data:
		sys.exit("no display list (is norns running?)")
	if len(sys.argv) > 1:
		w, h = (int(sys.argv[2]), int(sys.argv[3])) if len(sys.argv) > 3 else (512, 256)
		from PySide6 import QtGui as _g  # noqa: F401 (a QGuiApplication for the fonts)
		app = _g.QGuiApplication.instance() or _g.QGuiApplication(["norns_host.display"])
		render(data, w, h).save(sys.argv[1])
		print("frame %d -> %s" % (gen, sys.argv[1]))
	else:
		print(to_json(data, indent=1))
