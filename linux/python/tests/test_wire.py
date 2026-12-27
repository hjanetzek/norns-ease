"""norns_host.wire: OSC, sn_control_t, and the REPL websocket against a fake matron"""

import struct
import time

from norns_host import wire
from norns_host.testing import FakeRepl


def test_osc():
    m = wire.osc("/remote/key", 2, 1)
    assert m == b"/remote/key\0" + b",ii\0" + struct.pack(">ii", 2, 1)
    assert wire.osc("/param/x", 0.5) == b"/param/x\0\0\0\0" + b",d\0\0" + struct.pack(">d", 0.5)


def test_control():
    assert wire.control(wire.SN_CROW_IN, 1, 1500) == struct.pack("<BBh", 21, 1, 1500)
    assert wire.control(wire.SN_XY, 1, 99999) == struct.pack("<BBh", 16, 1, 32767)


def wait_for(cond, s=3.0):
    t = time.monotonic()
    while not cond() and time.monotonic() - t < s:
        time.sleep(0.01)
    return cond()


def test_repl_sends_lua_and_reconnects():
    fake = FakeRepl(0)
    repl = wire.Repl(fake.port)
    try:
        assert repl.send('print("hi")')
        assert repl.send("x" * 70000)                  # (a 64-bit length)
        assert wait_for(lambda: len(fake.received) == 2)
        assert fake.received[0] == 'print("hi")\n' and len(fake.received[1]) == 70001
        repl.sock.close()                              # (the connection broke)
        assert repl.send("y = 1")
        assert wait_for(lambda: fake.received[-1] == "y = 1\n")
    finally:
        repl.close()
        fake.close()
    assert not wire.Repl(fake.port, timeout=0.5).send("nobody")
