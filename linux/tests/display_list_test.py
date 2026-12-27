#!/usr/bin/env python3
# the display list (linux/display-list.md): a frame matron recorded (fixtures/dlist-shapes.lua
# drawn in a norns, fixtures/dlist-shapes.bin its list, fixtures/dlist-shapes-cairo.png the
# canvas cairo drew) decodes, and replayed at 1x with Qt (if PySide6 is there) it is matron's
# picture but for anti-aliased edges
import os
import sys

here = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(here, "..", "python"))
from norns_host import display as nd  # noqa: E402

failures = 0


def check(cond, what):
    global failures
    if not cond:
        failures += 1
        print("FAIL", what)


data = open(os.path.join(here, "fixtures", "dlist-shapes.bin"), "rb").read()
dl = nd.decode(data)
names = [op.name for op in dl.ops]
check(dl.width == 128 and dl.height == 64 and dl.flags == 0, "header")
check(names[0] == "clear" and names.count("text") == 2 and "mask" in names and names[-1] == "bitmap", "ops: %s" % names)
text = [op for op in dl.ops if op.name == "text"][0].fields
check(text["text"] == "hello norns" and text["file"] == "norns.ttf" and len(text["glyphs"]) == 11, "text op")
check('"op": "arc"' in nd.to_json(data), "json")
# an op of a newer format is skipped by its length
newer = bytearray(data)
newer[8:12] = (len(dl.ops) + 1).to_bytes(4, "little")
newer += (0x7F).to_bytes(2, "little") + b"\0\0" + (8).to_bytes(4, "little") + b"\1" * 8
check(len(nd.decode(bytes(newer)).ops) == len(dl.ops), "unknown op skipped")

try:
    os.environ.setdefault("QT_QPA_PLATFORM", "offscreen")
    from PySide6 import QtGui
except ImportError:
    print("(no PySide6: the replay is not checked)")
else:
    app = QtGui.QGuiApplication.instance() or QtGui.QGuiApplication(["display_list_test"])
    fonts = os.path.join(here, "..", "..", "resources")
    replay = nd.render(data, 128, 64, fonts_dir=fonts)
    cairo = QtGui.QImage(os.path.join(here, "fixtures", "dlist-shapes-cairo.png"))
    off = far = 0
    for y in range(64):
        for x in range(128):
            d = abs(QtGui.QColor(cairo.pixel(x, y)).red() - QtGui.QColor(replay.pixel(x, y)).red())
            off += d > 8
            far += d > 64
    print("replay at 1x: %d of 8192 pixels differ (%d by more than a quarter)" % (off, far))
    check(off < 8192 * 0.03 and far == 0, "replay against cairo")
    big = nd.render(data, 512, 256, fonts_dir=fonts)
    check(big.width() == 512 and QtGui.QColor(big.pixel(300, 120)).red() == 0, "4x")

print("display_list_test: %s" % ("%d failures" % failures if failures else "all pass"))
sys.exit(1 if failures else 0)
