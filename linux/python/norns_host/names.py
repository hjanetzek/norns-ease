# norns' names and numbers for a host, in one place: instance N's ports are the base + 10 * N, its
# JACK clients crone-N and matron-midi-N, its files N.shm (noodles_shm.h) and surface-norns-N.shm
# (ease-mpe's easempe_surface.h).

import os

OSC_PORT = 10111            # matron's OSC: /remote/key, /remote/enc, /param/<id>
WS_PORT = 5555              # matron's REPL (maiden's): nng's bus protocol over a websocket
REMOTE_PORT = 10204         # the window's / plugin's controls (plugin/remote_protocol.h, sn_control_t)
PORT_STRIDE = 10
WS_PROTOCOL = "bus.sp.nanomsg.org"
PROGRAM = "norns-run"
MAX_INSTANCES = 16          # (the most norns-run --server takes; NORNS_INSTANCES)
SURFACE_NAME = "norns"      # the client name in ease-mpe's surface file


class Ports:
	__slots__ = ("osc", "ws", "remote")

	def __init__(self, instance):
		n = PORT_STRIDE * int(instance)
		self.osc, self.ws, self.remote = OSC_PORT + n, WS_PORT + n, REMOTE_PORT + n

	def __repr__(self):
		return "Ports(osc=%d, ws=%d, remote=%d)" % (self.osc, self.ws, self.remote)


def ports(instance):
	return Ports(instance)


def ws_url(instance):
	return "ws://127.0.0.1:%d/" % ports(instance).ws


class JackPorts:
	"""Instance N's JACK ports: audio (crone-N's main pair; 3-6 are softcut's and SuperCollider's) and
	MIDI (matron's virtual device, NORNS_MIDI=virtual)"""
	__slots__ = ("client", "audio_in", "audio_out", "midi_client", "midi_in", "midi_out")

	def __init__(self, instance):
		self.client = "crone-%d" % instance
		self.audio_in = ["%s:input_%d" % (self.client, i) for i in (1, 2)]
		self.audio_out = ["%s:output_%d" % (self.client, i) for i in (1, 2)]
		self.midi_client = "matron-midi-%d" % instance
		self.midi_in = "%s:virtual in" % self.midi_client
		self.midi_out = "%s:virtual out" % self.midi_client

	def __repr__(self):
		return "JackPorts(%s, %s)" % (self.client, self.midi_client)


def jack_ports(instance):
	return JackPorts(instance)


def shm_dir():
	"""norns' shared memory files' directory, as norns finds it (nshm_dir)"""
	d = os.environ.get("NOODLES_SHM_DIR")
	if d:
		return d
	run = os.environ.get("XDG_RUNTIME_DIR")
	return os.path.join(run, "noodles") if run else "/tmp/noodles-%d" % os.getuid()


def shm_path(instance=0):
	return os.path.join(shm_dir(), "%d.shm" % int(instance))


def surface_dir():
	"""ease-mpe's surface files' directory (easempe_surface_dir)"""
	d = os.environ.get("EASEMPE_SURFACE_DIR")
	if d:
		return d
	run = os.environ.get("XDG_RUNTIME_DIR")
	return os.path.join(run, "ease-mpe") if run else "/tmp/ease-mpe-%d" % os.getuid()


def surface_path(instance=0):
	"""Instance N's ease-mpe surface (its grid and arc): surface-norns-N.shm"""
	return os.path.join(surface_dir(), "surface-%s-%d.shm" % (SURFACE_NAME, int(instance)))


def run_dir():
	"""norns_host's own files (the pid files of what it started): $NORNS_HOST_DIR, else
	$XDG_RUNTIME_DIR/norns-host, else /tmp/norns-host-<uid>"""
	d = os.environ.get("NORNS_HOST_DIR")
	if d:
		return d
	run = os.environ.get("XDG_RUNTIME_DIR")
	return os.path.join(run, "norns-host") if run else "/tmp/norns-host-%d" % os.getuid()


def norns_path(path, home):
	"""A path in norns' home as norns names it (/home/we/...): matron's virtual home maps it back, and
	a script's data (dust/data/<script>) lands where norns expects it. Paths outside home stay"""
	rel = os.path.relpath(os.path.abspath(path), os.path.abspath(home))
	return path if rel.startswith("..") else "/home/we/" + rel


def lua_str(s):
	"""s inside a Lua "..." string"""
	return s.replace("\\", "\\\\").replace('"', '\\"').replace("\n", "\\n").replace("\r", "\\r")
