"""norns_host.scripts and names: dust/code's scripts as norns lists them; ports, paths and JACK names"""

from norns_host import names, scripts


def test_list_scripts(tmp_path):
    code = tmp_path / "dust" / "code"
    (code / "awake").mkdir(parents=True)
    (code / "awake" / "awake.lua").write_text("-- awake: time changes\n-- 2.4.0 @tehn\n\nlocal x = 1\n")
    (code / "awake" / "alt.lua").write_text("\n-- another\nprint(1)\n")
    (code / "Bees").mkdir()
    (code / "Bees" / "b.lua").write_text("print(1)\n")
    (code / "empty").mkdir()
    got = scripts.list_scripts(str(tmp_path))
    assert [(s.name, s.main) for s in got] == [("awake", True), ("awake/alt", False), ("Bees/b", False)]
    assert got[0].description == "awake: time changes\n2.4.0 @tehn" and got[1].description == "another"
    assert got[2].description == "" and got[0].path == str(code / "awake" / "awake.lua")


def test_names(monkeypatch):
    p = names.ports(2)
    assert (p.osc, p.ws, p.remote) == (10131, 5575, 10224)
    j = names.jack_ports(1)
    assert j.audio_in == ["crone-1:input_1", "crone-1:input_2"] and j.midi_in == "matron-midi-1:virtual in"
    monkeypatch.delenv("EASEMPE_SURFACE_DIR", raising=False)
    monkeypatch.setenv("XDG_RUNTIME_DIR", "/run/user/7")
    assert names.surface_path(3) == "/run/user/7/ease-mpe/surface-norns-3.shm"
    monkeypatch.delenv("NOODLES_SHM_DIR", raising=False)
    assert names.shm_path(3) == "/run/user/7/noodles/3.shm"
    assert names.norns_path("/h/dust/code/x/x.lua", "/h") == "/home/we/dust/code/x/x.lua"
    assert names.norns_path("/elsewhere/y.lua", "/h") == "/elsewhere/y.lua"
    assert names.lua_str('a"b\\c\n') == 'a\\"b\\\\c\\n'
