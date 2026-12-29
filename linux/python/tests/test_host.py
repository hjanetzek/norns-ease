"""norns_host.host: the processes, the script's load, events and instances(), against a fake norns-run
(python3 -m norns_host.testing). The norns here are numbered from 9 up: their ports (5645, 10201, ..)
aren't a real norns' (0-3)."""

import os
import signal
import subprocess
import sys
import time

import pytest

from norns_host import host as H, shm as ns
from norns_host.testing import FakeNorns

PYDIR = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")


@pytest.fixture
def env(tmp_path, monkeypatch):
    for k, d in (("NOODLES_SHM_DIR", "shm"), ("NORNS_HOST_DIR", "run")):
        (tmp_path / d).mkdir()
        monkeypatch.setenv(k, str(tmp_path / d))
    prog = tmp_path / "norns-run"
    prog.write_text('#!/bin/sh\nexec "%s" -m norns_host.testing "$@"\n' % sys.executable)
    prog.chmod(0o755)
    (tmp_path / "home" / "dust" / "code" / "x").mkdir(parents=True)
    e = dict(os.environ, PYTHONPATH=PYDIR, FAKE_NORNS_READY_S="0.3")
    return tmp_path, str(prog), e


def make_host(env, **kw):
    tmp, prog, e = env
    return H.NornsHost(str(tmp / "home"), max_instances=kw.pop("max_instances", 12), env=e, program=prog, **kw)


def poll_until(host, cond, s=5.0):
    t = time.monotonic()
    while time.monotonic() - t < s:
        for inst in list(host.owned.values()) + list(host.attached.values()):
            inst.shm.t_check = 0
        host.poll()
        if cond():
            return True
        time.sleep(0.05)
    return False


def test_start_ready_load_stop(env):
    tmp = env[0]
    host = make_host(env)
    events = []
    inst = host.start(instance=9)
    inst.on_event = lambda i, ev, data: events.append(ev)
    try:
        assert host.server is not None and host.server.poll() is None
        assert inst.loading == "starting"
        script = str(tmp / "home" / "dust" / "code" / "x" / "x.lua")
        inst.load(script)
        assert inst.status_text == "starting"
        assert poll_until(host, lambda: inst.script[1] == "running")
        assert inst.ready and inst.script == (script, "running", None) and inst.status_text == "x"
        assert inst.loading is None
        assert {"restart", "ready", "script"} <= set(events)
        infos = host.instances()
        assert [(i.instance, i.owned, i.ready, i.script_state) for i in infos] == [(9, True, True, "running")]
        assert infos[0].script == script
        assert H.PidFile("instance-9").running() == inst.proc.pid
    finally:
        host.stop_all()
    assert host.server is None and inst.proc is None
    assert not os.path.exists(H.PidFile("server").path)
    assert not os.path.exists(os.path.join(os.environ["NOODLES_SHM_DIR"], "9.shm"))


def test_a_failed_script_is_reported_once_and_not_retried(env):
    tmp = env[0]
    host = make_host(env)
    inst = host.start(instance=10, script=str(tmp / "home" / "dust" / "code" / "x" / "fail.lua"))
    failed = []
    inst.on_event = lambda i, ev, data: failed.append(data) if ev == "script_failed" else None
    try:
        assert poll_until(host, lambda: inst.script[1] == "failed")
        for _ in range(5):
            poll_until(host, lambda: False, 0.1)
        assert len(failed) == 1 and inst.status_text == "fail failed" and "norns-10.log" in inst.script[2]
        assert inst.sent is not None
    finally:
        host.stop_all()


def test_a_dead_server_restarts_the_norns(env, monkeypatch):
    monkeypatch.setattr(H, "SERVER_RETRY_S", 0.0)
    host = make_host(env)
    inst = host.start(instance=9)
    try:
        assert poll_until(host, lambda: inst.ready)
        old_server, old_proc = host.server.pid, inst.proc.pid
        restarts = []
        inst.on_event = lambda i, ev, data: restarts.append(ev) if ev == "restart" else None
        os.killpg(old_server, signal.SIGKILL)
        assert poll_until(host, lambda: host.server.pid != old_server and inst.proc.pid != old_proc and inst.ready)
        assert restarts and host.server_gen == 2
    finally:
        host.stop_all()


def test_an_exited_norns_is_reported(env):
    host = make_host(env)
    inst = host.start(instance=9)
    events = []
    inst.on_event = lambda i, ev, data: events.append(ev)
    try:
        assert poll_until(host, lambda: inst.ready)
        os.killpg(inst.proc.pid, signal.SIGKILL)
        assert poll_until(host, lambda: inst.state == H.EXITED)
        assert "exited" in events and inst.proc is None
        inst.restart()
        assert poll_until(host, lambda: inst.ready)
    finally:
        host.stop_all()


def test_free_numbers_skip_running_norns_and_the_limit(env):
    shm_dir = os.environ["NOODLES_SHM_DIR"]
    other = FakeNorns(shm_dir, instance=0)          # (a norns another host runs: this process's pid)
    host = make_host(env, max_instances=2)
    try:
        assert host.free_instance() == 1
        info = host.instances()
        assert [(i.instance, i.owned) for i in info] == [(0, False)]
        with pytest.raises(H.NornsHostError):
            host.start(instance=0)
        with pytest.raises(H.NornsHostError):
            host.start(instance=5)
    finally:
        other.close()


def test_a_leftover_of_an_ended_host_is_stopped_never_another_hosts(env):
    tmp, prog, e = env
    # an earlier host (a process that ended) left its server running: stopped by the next host's start
    starter = subprocess.run([sys.executable, "-c", (
        "import sys, subprocess; sys.path.insert(0, %r)\n"
        "from norns_host import host as H\n"
        "p = subprocess.Popen([%r, '--server'], start_new_session=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)\n"
        "H.PidFile('server').write(p.pid); print(p.pid)") % (PYDIR, prog)],
        capture_output=True, text=True, env=e, timeout=20)
    left = int(starter.stdout.split()[-1])
    assert H.PidFile("server").running() == left and not H.PidFile("server").host_alive()
    # a process the host didn't start, of the same program: never touched
    stranger = subprocess.Popen([prog, "--server"], env=e, start_new_session=True)
    host = make_host(env)
    try:
        inst = host.start(instance=9)
        assert host.server.pid != left
        assert not H.pid_alive(left)
        assert stranger.poll() is None
        assert poll_until(host, lambda: inst.ready)
    finally:
        host.stop_all()
        stranger.terminate()
        stranger.wait()


def test_another_live_hosts_server_is_not_touched(env):
    tmp, prog, e = env
    srv = subprocess.Popen([prog, "--server"], env=e, start_new_session=True)
    H.PidFile("server").write(srv.pid)              # (this process: a host that runs)
    host = make_host(env)
    host.server_pidfile = H.PidFile("server")
    try:
        # the pid file's host is this very process, as another NornsHost in it would be: not a leftover
        with pytest.raises(H.NornsHostError):
            host.start(instance=9)
        assert srv.poll() is None
    finally:
        srv.terminate()
        srv.wait()
        H.PidFile("server").remove()


def test_attach_shows_another_hosts_norns(env):
    tmp = env[0]
    a, b = make_host(env), make_host(env)
    inst = a.start(instance=11, script=str(tmp / "home" / "dust" / "code" / "x" / "x.lua"))
    try:
        assert poll_until(a, lambda: inst.script[1] == "running")
        seen = b.attach(11)
        assert poll_until(b, lambda: seen.ready and seen.script[1] == "running")
        assert not seen.owned and seen.script[0].endswith("x/x.lua")
        with pytest.raises(H.NornsHostError):
            seen.restart()
        b.stop(seen)
        assert inst.proc.poll() is None                 # (letting go of it doesn't stop it)
    finally:
        a.stop_all()


def test_mods_per_instance(tmp_path):
    host = H.NornsHost(str(tmp_path / "home"), max_instances=2, env={})
    a = H.NornsInstance(host, 0, owned=True)
    b = H.NornsInstance(host, 1, owned=True)
    a.mods = ["nb_tonic", "midigrid"]
    assert a.env()["NORNS_MODS"] == "nb_tonic,midigrid"
    assert "NORNS_MODS" not in b.env()          # the home's shared system.mods
    a.mods = []
    assert a.env()["NORNS_MODS"] == ""           # none
    data = tmp_path / "home" / "dust" / "data"
    data.mkdir(parents=True)
    (data / "system.mods.0").write_text('return {\n{\n  "nb_plak",\n},\n}\n')
    (data / "system.mods").write_text('return {\n{\n  "passthrough",\n},\n}\n')
    assert a.current_mods() == ["nb_plak"]
    assert b.current_mods() == ["passthrough"]
