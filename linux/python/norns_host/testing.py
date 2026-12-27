# Fakes of a norns for a host's tests (norns_host's, ease-mpe's, zynthian's):
#
#   FakeNorns(directory, instance)  writes a norns' shared memory file as norns does (nshm_t, seq odd
#                                   while it writes): its state, script, parameters, display list, crow
#   FakeRepl(port)                  matron's REPL websocket: records what Lua it was sent
#   python3 -m norns_host.testing --server | --instance
#                                   a fake norns-run (NornsHost(program=...)): --instance runs a
#                                   FakeNorns ready after FAKE_NORNS_READY_S (0.2) and a FakeRepl that
#                                   "loads" norns.script.load("...") scripts (running, or failed when the
#                                   path holds "fail"); --server only waits. Both end on SIGTERM

import os
import re
import signal
import socket
import struct
import sys
import threading
import time
import base64
import hashlib

from . import names, shm as ns


class FakeNorns:
	"""Writes a version 1 file the way norns' remote.c does: seq odd while it writes"""

	def __init__(self, directory=None, instance=0, prmv=True, pid=None):
		directory = directory or names.shm_dir()
		os.makedirs(directory, mode=0o700, exist_ok=True)
		self.path = os.path.join(directory, "%d.shm" % instance)
		self.instance = instance
		self.prmv = prmv
		tmp = self.path + ".tmp"
		with open(tmp, "wb") as f:
			f.write(b"\0" * (ns.SIZE_CROW if prmv else ns.SIZE))
		os.chmod(tmp, 0o600)
		os.replace(tmp, self.path)
		self.f = open(self.path, "r+b")
		self.seq = 0
		self.frames = {}
		self.instance_id = 0x1234
		self.start(0x1234, pid)

	def put(self, off, data):
		self.f.seek(off)
		self.f.write(data)
		self.f.flush()

	def read(self, off, n):
		self.f.seek(off)
		return self.f.read(n)

	def begin(self):
		self.seq |= 1
		self.put(ns.SEQ_OFF, struct.pack("<I", self.seq))

	def end(self):
		self.seq += 1
		self.put(ns.SEQ_OFF, struct.pack("<I", self.seq))

	def start(self, instance_id, pid=None):
		"""norns (re)started: a new instance_id, state starting, no script"""
		self.instance_id = instance_id
		self.begin()
		self.put(0, struct.pack("<6I", ns.MAGIC, ns.VERSION, self.seq, ns.SIZE_CROW if self.prmv else ns.SIZE,
		                        0x3FF if self.prmv else 0x3F, 0))
		self.put(24, struct.pack("<4I", self.instance, instance_id, os.getpid() if pid is None else pid, 0))
		self.beat()
		for block, size in ((ns.SCREEN, 33048), (ns.FOLLOW, ns.FOLLOW_SIZE), (ns.HOME, ns.HOME_SIZE),
		                    (ns.PARAMS, 65560)):
			self.put(block[0], struct.pack("<4I", block[1], 1, size, 0))
		if self.prmv:
			self.put(ns.PRMV[0], struct.pack("<4I", ns.PRMV[1], 1, ns.SIZE_PRMV - ns.PRMV[0], 0))
			self.put(ns.SCRIPT[0], struct.pack("<4I", ns.SCRIPT[1], 1, ns.SCRIPT_SIZE, 0))
			self.put(ns.SCRIPT[0] + 16, bytes(ns.SCRIPT_SIZE - 16))
			self.put(ns.CROW[0], struct.pack("<4I", ns.CROW[1], 1, ns.CROW_SIZE, 0))
		self.layout_frame = self.values_frame = 0
		self.end()

	def set_state(self, state):
		"""The header's state word: ns.STATE_STARTING, STATE_READY, STATE_FAILED"""
		self.begin()
		self.put(36, struct.pack("<I", state))
		self.end()

	def beat(self, ago_ms=0):
		self.put(40, struct.pack("<Q", ns.now_ms() - ago_ms))

	def block(self, block, body_off, data):
		self.begin()
		self.put(block[0] + body_off, data)
		fr = self.frames.get(block[0], 0) + 1
		self.frames[block[0]] = fr
		self.put(block[0] + 12, struct.pack("<I", fr))
		self.end()

	def layout(self, lines):
		"""The parameters' layout (lines of 11 fields: index id name group type min max default step
		options owner)"""
		t = "".join("\t".join(str(f) for f in line) + "\n" for line in lines).encode()
		self.begin()
		self.layout_frame += 1
		self.put(ns.PRMV_COUNTS, struct.pack("<4I", self.layout_frame, self.values_frame, len(lines), len(t)))
		self.put(ns.PRMV_LAYOUT, t)
		self.end()

	def value(self, i, value, text, gen):
		self.begin()
		self.values_frame += 1
		self.put(ns.PRMV_COUNTS + 4, struct.pack("<I", self.values_frame))
		self.put(ns.PRMV_VALUES + i * ns.PRMV_REC.size, ns.PRMV_REC.pack(gen, 0, value, text.encode()))
		self.end()

	def script(self, state, path="", real=""):
		"""The running script block: a new frame, its state (ns.SCRIPT_*) and paths"""
		self.begin()
		self.frames[ns.SCRIPT[0]] = self.frames.get(ns.SCRIPT[0], 0) + 1
		self.put(ns.SCRIPT[0] + 12, struct.pack("<I", self.frames[ns.SCRIPT[0]]))
		self.put(ns.SCRIPT[0] + 16, struct.pack("<II", state, 0) + path.encode().ljust(512, b"\0")
		         + real.encode().ljust(512, b"\0"))
		self.end()

	def dlist(self, data, gen):
		"""A new screen display list into the other buffer, flipped between two seq increments"""
		seq, which = struct.unpack("<2I", self.read(ns.DLIST_SEQ, 8))
		w = 1 - (which & 1)
		self.put(ns.DLIST_BUF + w * ns.DLIST_BYTES, data)
		self.put(ns.DLIST_SEQ, struct.pack("<I", seq + 1))
		self.put(ns.DLIST_SEQ + 4, struct.pack("<I", w))
		self.put(ns.DLIST_SEQ + 8 + 4 * w, struct.pack("<I", len(data)))
		self.put(ns.DLIST_SEQ + 16 + 4 * w, struct.pack("<I", gen))
		self.put(ns.DLIST_SEQ, struct.pack("<I", seq + 2))

	def close(self, unlink=False):
		self.f.close()
		if unlink:
			try:
				os.unlink(self.path)
			except OSError:
				pass


def _recv_exact(c, n):
	b = b""
	while len(b) < n:
		part = c.recv(n - len(b))
		if not part:
			raise OSError("closed")
		b += part
	return b


class FakeRepl:
	"""matron's REPL websocket on 127.0.0.1:port (a thread): received holds the text frames sent;
	on_lua(text) is called for each"""

	def __init__(self, port, on_lua=None):
		self.received = []
		self.on_lua = on_lua
		self.sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
		self.sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
		self.sock.bind(("127.0.0.1", port))
		self.sock.listen(4)
		self.port = self.sock.getsockname()[1]
		self.stopped = False
		self.thread = threading.Thread(target=self._serve, name="fake matron REPL", daemon=True)
		self.thread.start()

	def close(self):
		self.stopped = True
		try:
			self.sock.shutdown(socket.SHUT_RDWR)
		except OSError:
			pass
		self.sock.close()

	def _serve(self):
		while not self.stopped:
			try:
				c, _ = self.sock.accept()
			except OSError:
				return
			threading.Thread(target=self._client, args=(c,), daemon=True).start()

	def _client(self, c):
		try:
			req = b""
			while b"\r\n\r\n" not in req:
				part = c.recv(4096)
				if not part:
					return
				req += part
			key = re.search(rb"Sec-WebSocket-Key: *(\S+)", req).group(1)
			acc = base64.b64encode(hashlib.sha1(key + b"258EAFA5-E914-47DA-95CA-C5AB0DC85B11").digest())
			c.sendall(b"HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
			          b"Sec-WebSocket-Accept: " + acc + b"\r\nSec-WebSocket-Protocol: " + names.WS_PROTOCOL.encode()
			          + b"\r\n\r\n")
			while True:
				b0, b1 = _recv_exact(c, 2)
				n = b1 & 0x7F
				if n == 126:
					n = struct.unpack(">H", _recv_exact(c, 2))[0]
				elif n == 127:
					n = struct.unpack(">Q", _recv_exact(c, 8))[0]
				mask = _recv_exact(c, 4) if b1 & 0x80 else b"\0\0\0\0"
				data = bytes(x ^ mask[i & 3] for i, x in enumerate(_recv_exact(c, n)))
				if b0 & 0x0F == 8:
					return
				text = data.decode("utf-8", "replace")
				self.received.append(text)
				c.sendall(b"\x81\x02ok")                  # (a reply the host never reads)
				if self.on_lua:
					self.on_lua(text)
		except (OSError, AttributeError):
			pass
		finally:
			c.close()


def _main(argv):
	"""A fake norns-run (see the top)"""
	mode = argv[1] if len(argv) > 1 else ""
	stop = threading.Event()
	signal.signal(signal.SIGTERM, lambda *_: stop.set())
	signal.signal(signal.SIGINT, lambda *_: stop.set())
	if mode == "--server":
		stop.wait()
		return 0
	if mode != "--instance":
		print("usage: python3 -m norns_host.testing --server | --instance", file=sys.stderr)
		return 2
	n = int(os.environ.get("NORNS_INSTANCE", "0"))
	home = os.environ.get("NORNS_HOME", "")
	fake = FakeNorns(instance=n)
	fake.start(int(time.time() * 1000) & 0xFFFFFFFF or 1)
	lock = threading.Lock()

	def on_lua(text):
		m = re.match(r'norns\.script\.load\("(.*)"\)', text.strip())
		if not m:
			return
		path = m.group(1)
		real = os.path.join(home, path[len("/home/we/"):]) if path.startswith("/home/we/") else path
		with lock:
			fake.script(ns.SCRIPT_LOADING, path, real)
			fake.script(ns.SCRIPT_ERROR if "fail" in path else ns.SCRIPT_RUNNING, path, real)

	repl = FakeRepl(names.ports(n).ws, on_lua)
	t0 = time.monotonic()
	ready_s = float(os.environ.get("FAKE_NORNS_READY_S", "0.2"))
	ready = False
	while not stop.wait(0.05):
		with lock:
			fake.beat()
			if not ready and time.monotonic() - t0 >= ready_s:
				ready = True
				fake.set_state(ns.STATE_READY)
	repl.close()
	fake.close(unlink=True)
	return 0


if __name__ == "__main__":
	sys.exit(_main(sys.argv))
