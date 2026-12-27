"""norns_host.params: the PRMV block as a plain model: the script's turnable parameters with their
sections, finite ranges, norns' texts, and what a change sends"""

import struct

import pytest

from norns_host import params as P, shm as ns, wire
from norns_host.testing import FakeNorns

LAYOUT = [
    (1, "output_level", "output", "LEVELS", "control", "-inf", "6", "0", "", "", "system"),
    (2, "cutoff", "cutoff", "filter", "control", "50", "5000", "800", "", "", "script"),
    (3, "shape", "shape", "osc", "option", "", "", "1", "", "sine\x1fsaw\x1fsquare", "script"),
    (4, "steps", "steps", "seq", "number", "1", "16", "8", "1", "", "script"),
    (5, "hold", "hold", "seq", "binary", "", "", "0", "", "", "script"),
    (6, "sample", "sample", "", "file", "", "", "", "", "", "script"),
]


@pytest.fixture
def fake(tmp_path, monkeypatch):
    monkeypatch.setenv("NOODLES_SHM_DIR", str(tmp_path))
    f = FakeNorns(str(tmp_path))
    r = ns.NornsShm()
    r.attach()
    yield f, r
    f.close()
    r.close()


def test_the_scripts_turnable_parameters(fake):
    f, r = fake
    f.layout(LAYOUT)
    p = P.Params()
    assert p.update(r, "x") == (True, ["cutoff", "shape", "steps", "hold"])    # (the first values: all)
    assert [c["id"] for c in p.controls] == ["cutoff", "shape", "steps", "hold"]   # (no system's, no file)
    shape = p.by_id["shape"]
    assert (shape["min"], shape["max"], shape["options"]) == (1.0, 3.0, ["sine", "saw", "square"])
    assert [c["section"] for c in p.controls] == ["filter", "osc", "seq", "seq"]
    assert p.by_id["steps"]["step"] == 1.0 and p.by_id["cutoff"]["step"] is None
    assert p.update(r, "x") == (False, [])                # (nothing moved)


def test_values_and_norns_texts(fake):
    f, r = fake
    f.layout(LAYOUT)
    p = P.Params()
    p.update(r)
    assert p.text("cutoff") == ""                       # (norns wrote none yet)
    f.value(1, 1200.0, "1200.0 Hz", gen=3)
    assert p.update(r) == (False, ["cutoff"])
    assert p.value("cutoff") == 1200.0 and p.text("cutoff") == "1200.0 Hz"
    assert p.text("cutoff", 1200.0) == "1200.0 Hz" and p.text("cutoff", 900.0) is None
    f.value(1, 1200.0, "1200.0 Hz", gen=3)                # (the same gen: no change)
    assert p.update(r) == (False, [])


def test_a_value_goes_as_a_double_on_its_step(fake):
    f, r = fake
    f.layout([(1, "hipass", "hipass", "", "control", "0", "100", "0", "0.5", "", "script"),
              (2, "go", "go", "", "trigger", "", "", "", "", "", "script")])
    p = P.Params()
    p.update(r)
    assert p.wire_value("hipass", 17.000001668930054) == 17.0     # (what a float32 makes of 17)
    assert p.message("hipass", 17.2) == wire.osc("/param/hipass", 17.0)
    assert p.message("hipass", 17.2)[-8:] == struct.pack(">d", 17.0)
    assert p.wire_value("go", 0) == 1.0
    assert p.message("nope", 1) is None


def test_inf_ranges_become_finite(fake):
    f, r = fake
    f.layout([(1, "lvl", "lvl", "", "control", "-inf", "inf", "-inf", "", "", "script")])
    p = P.Params()
    p.update(r)
    c = p.by_id["lvl"]
    assert (c["min"], c["max"], c["default"]) == (-96.0, 96.0, None)


def test_unnamed_separators_make_sections_named_by_their_parameters():
    sep = []
    # mlr: params:add_separator() without a name before each track (norns names them all "separator");
    # the separators themselves aren't records: the index jumps there
    for t, base in ((1, 10), (2, 20)):
        for k, n in enumerate(("vol", "pan", "rec", "pre")):
            sep.append((base + k, f"{t}{n}", f"{t}{n}", "separator"))
    sep += [(30, "cutoff", "filter cutoff", "separator"), (31, "res", "filter res", "separator"),
            (40, "a", "alpha", "separator"), (41, "b", "beta", "separator"), (50, "rate", "rate", "crow")]
    params = [{"index": i, "id": pid, "name": name, "group": g} for i, pid, name, g in sep]
    names = P.sections(params, "mlr")
    got = []
    for q in params:
        if not got or got[-1] != names[id(q)]:
            got.append(names[id(q)])
    assert got == ["mlr 1", "mlr 2", "filter", "mlr 4", "crow"]


def test_a_restart_reads_everything_again(fake):
    f, r = fake
    f.layout(LAYOUT)
    p = P.Params()
    p.update(r)
    p.reset()
    assert p.update(r)[0] is True
