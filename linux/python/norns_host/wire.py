# What norns_host says to a norns, with the standard library only:
#   Repl     Lua into matron's REPL, as maiden does: nng's bus protocol over a websocket (text frames)
#   osc()    an OSC message (matron's /remote/key, /remote/enc, /param/<id>)
#   control  plugin/remote_protocol.h's sn_control_t (u8 kind, u8 n, i16 value) by UDP

import base64
import logging
import os
import socket
import struct

from .names import WS_PROTOCOL

log = logging.getLogger("norns_host")

# remote_protocol.h's sn_control_t kinds (8-12 were the grid's and arc's: ease-mpe's surface now)
SN_PARAMS, SN_XY, SN_XY_MAP, SN_XY_DEPTH, SN_CROW_PLUG, SN_CROW_IN = 14, 16, 17, 19, 20, 21


def _osc_str(s):
	b = s.encode() + b"\0"
	return b + b"\0" * (-len(b) % 4)


def osc(address, *args):
	"""An OSC message: ints as i, floats as d (norns' numbers are doubles), str as s"""
	tags, data = ",", b""
	for a in args:
		if isinstance(a, bool) or isinstance(a, int):
			tags += "i"
			data += struct.pack(">i", int(a))
		elif isinstance(a, float):
			tags += "d"
			data += struct.pack(">d", a)
		elif isinstance(a, str):
			tags += "s"
			data += _osc_str(a)
		else:
			raise TypeError("OSC: %r" % (a,))
	return _osc_str(address) + _osc_str(tags) + data


def control(kind, n, value):
	"""An sn_control_t datagram"""
	return struct.pack("<BBh", kind, n, max(-32768, min(32767, int(value))))


class Repl:
	"""A websocket to matron's REPL, opened on the first send and again after a failure"""

	def __init__(self, port, timeout=2.0):
		self.port = port
		self.timeout = timeout
		self.sock = None

	def close(self):
		if self.sock is not None:
			try:
				self.sock.close()
			except OSError:
				pass
			self.sock = None

	def _open(self):
		s = socket.create_connection(("127.0.0.1", self.port), timeout=self.timeout)
		try:
			key = base64.b64encode(os.urandom(16)).decode()
			s.sendall(("GET / HTTP/1.1\r\nHost: 127.0.0.1:%d\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
			           "Sec-WebSocket-Key: %s\r\nSec-WebSocket-Version: 13\r\nSec-WebSocket-Protocol: %s\r\n\r\n"
			           % (self.port, key, WS_PROTOCOL)).encode())
			got = b""
			while b"\r\n\r\n" not in got:
				part = s.recv(4096)
				if not part:
					raise OSError("matron closed the websocket during its handshake")
				got += part
				if len(got) > 16384:
					raise OSError("websocket handshake: no end")
			status = got.split(b"\r\n", 1)[0]
			if b" 101 " not in status + b" ":
				raise OSError("websocket handshake: %s" % status.decode("latin-1"))
		except BaseException:
			s.close()
			raise
		self.sock = s

	def _drain(self):
		"""matron's replies (the REPL's output) aren't read: dropped, so they never fill the socket"""
		try:
			self.sock.setblocking(False)
			while True:
				if not self.sock.recv(65536):
					raise OSError("matron closed the websocket")
		except BlockingIOError:
			pass
		finally:
			if self.sock is not None:
				self.sock.settimeout(self.timeout)

	def _frame(self, text):
		data = text.encode()
		n = len(data)
		head = bytes([0x81])                      # FIN, text
		if n < 126:
			head += bytes([0x80 | n])
		elif n < 65536:
			head += bytes([0x80 | 126]) + struct.pack(">H", n)
		else:
			head += bytes([0x80 | 127]) + struct.pack(">Q", n)
		mask = os.urandom(4)
		return head + mask + bytes(b ^ mask[i & 3] for i, b in enumerate(data))

	def send(self, code):
		"""Runs Lua in matron. True if sent"""
		for _ in range(2):
			try:
				if self.sock is None:
					self._open()
				self._drain()
				self.sock.sendall(self._frame(code + "\n"))
				return True
			except OSError as e:
				log.debug("norns websocket (port %d) => %s", self.port, e)
				self.close()
		return False
