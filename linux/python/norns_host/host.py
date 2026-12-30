# norns processes for a host: one shared SuperCollider (`NORNS_INSTANCES=max norns-run --server`) and
# a norns per instance N (`NORNS_INSTANCE=N norns-run --instance`), and what a host needs of each.
#
#   host = NornsHost(home)                    (nothing starts yet; no threads, ever)
#   inst = host.start(script="/.../dust/code/awake/awake.lua")   (the server with the first)
#   ...  host.poll() ~10 times a second: restarts, the script's load, events, the parameters
#   host.stop(inst) / host.stop_all()          (the server with the last)
#   host.instances()                          every running norns, also ones this host didn't start
#
# What this host started is in pid files (names.run_dir()): a later host stops a leftover of an earlier
# one that ended without stopping it (by pid file, the process's start time and its session), never
# anything found by a name pattern. A server another running host owns is not touched.

import logging
import os
import re
import signal
import socket
import subprocess
import time

from . import names, shm as nshm, wire
from .params import Params

log = logging.getLogger("norns_host")

SERVER_RETRY_S = 10.0       # a server that ends sooner after its start isn't started again at once
PLUG_S = 1.0                # a wanted virtual device is said again this often (norns lets it go after 3 s)
DEVICES = {"crow": wire.SN_CROW_PLUG}
STOP_WAIT_S = 10.0

# Instance.state
STARTING, STARTING_SC, READY, FAILED, EXITED = "starting", "starting SuperCollider", "ready", "failed", "exited"
SCRIPT_STATES = {nshm.SCRIPT_NONE: "none", nshm.SCRIPT_LOADING: "loading", nshm.SCRIPT_RUNNING: "running",
                 nshm.SCRIPT_ERROR: "failed"}


class NornsHostError(RuntimeError):
	pass


# ---- pid files -------------------------------------------------------------------------------------

def _proc_stat(pid):
	"""(start time in clock ticks, session id) of a running process (not a zombie), or None"""
	try:
		with open("/proc/%d/stat" % pid) as f:
			s = f.read()
	except OSError:
		return None
	f = s[s.rindex(")") + 2:].split()       # (after the command, which may hold spaces)
	try:
		return None if f[0] in ("Z", "X") else (int(f[19]), int(f[3]))
	except (IndexError, ValueError):
		return None


def pid_alive(pid):
	return _proc_stat(pid) is not None


class PidFile:
	"""<run_dir>/<name>.pid: the process's pid and start time, and its host's (who started it)"""

	def __init__(self, name):
		self.path = os.path.join(names.run_dir(), name + ".pid")

	def write(self, pid):
		os.makedirs(os.path.dirname(self.path), mode=0o700, exist_ok=True)
		me, it = _proc_stat(os.getpid()), _proc_stat(pid)
		tmp = self.path + ".tmp"
		with open(tmp, "w") as f:
			f.write("%d %d %d %d\n" % (pid, it[0] if it else 0, os.getpid(), me[0] if me else 0))
		os.replace(tmp, self.path)

	def read(self):
		"""(pid, start, host_pid, host_start) or None"""
		try:
			with open(self.path) as f:
				v = [int(x) for x in f.read().split()]
			return tuple(v[:4]) if len(v) >= 4 else None
		except (OSError, ValueError):
			return None

	def remove(self):
		try:
			os.unlink(self.path)
		except OSError:
			pass

	def running(self):
		"""The pid of the process it names if that still runs (the same start time), else None"""
		got = self.read()
		if not got:
			return None
		st = _proc_stat(got[0])
		return got[0] if st and st[0] == got[1] else None

	def host_alive(self):
		"""Its host (the process that started it) still runs"""
		got = self.read()
		if not got:
			return False
		if got[2] == os.getpid():
			return True
		st = _proc_stat(got[2])
		return bool(st and st[0] == got[3])

	def stop_leftover(self, what):
		"""What this file names runs, but the host that started it ended: SIGTERM to its session (it was
		started in one of its own), waited for. True if there was one"""
		pid = self.running()
		if pid is None:
			self.remove()
			return False
		if self.host_alive():
			return False
		log.warning("norns: stopping a leftover %s (pid %d) of an earlier host", what, pid)
		st = _proc_stat(pid)
		try:
			if st and st[1] == pid:
				os.killpg(pid, signal.SIGTERM)
			else:
				os.kill(pid, signal.SIGTERM)
		except OSError:
			pass
		t = time.monotonic()
		while self.running() is not None and time.monotonic() - t < STOP_WAIT_S:
			time.sleep(0.1)
		if self.running() is not None:
			try:
				os.killpg(pid, signal.SIGKILL) if st and st[1] == pid else os.kill(pid, signal.SIGKILL)
			except OSError:
				pass
		self.remove()
		return True


def _stop_process(proc, what):
	"""SIGTERM to the process's session (norns-run stops what it started), SIGKILL after STOP_WAIT_S"""
	if proc is None or proc.poll() is not None:
		return
	log.info("norns: stopping %s (pid %d)", what, proc.pid)
	try:
		os.killpg(proc.pid, signal.SIGTERM)
	except OSError:
		proc.terminate()
	try:
		proc.wait(timeout=STOP_WAIT_S)
	except subprocess.TimeoutExpired:
		try:
			os.killpg(proc.pid, signal.SIGKILL)
		except OSError:
			proc.kill()
		proc.wait()


# ---- an instance -----------------------------------------------------------------------------------

class InstanceInfo:
	"""A running norns (host.instances()): its number, pid, state, script and whether this host owns it"""
	__slots__ = ("instance", "pid", "ready", "state", "script", "script_state", "owned")

	def __init__(self, **kw):
		for k in self.__slots__:
			setattr(self, k, kw.get(k))

	def __repr__(self):
		return "InstanceInfo(%d, pid=%s, %s, %r %s%s)" % (self.instance, self.pid, self.state, self.script,
		                                                 self.script_state, ", owned" if self.owned else "")


class NornsInstance:
	"""norns instance N: started by a NornsHost (owned) or attached to (NornsHost.attach)

	Events (on_event(instance, event), and the counter changes): "restart" (a new norns: instance_id),
	"ready" (ready changed), "state" (state / status_text changed), "script" (the running script or its
	state changed), "script_failed" (the wanted script failed: once per load), "params" (a new layout),
	"values" (with the ids), "exited" (the process ended)."""

	def __init__(self, host, n, owned):
		self.host = host
		self.n = n
		self.owned = owned
		self.ports = names.ports(n)
		self.jack = names.jack_ports(n)
		self.shm_path = names.shm_path(n)
		self.surface_path = names.surface_path(n)
		self.shm = nshm.NornsShm(instance=n)
		self.params = Params()
		self.repl = wire.Repl(self.ports.ws)
		self.udp = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
		self.proc = None
		self.pidfile = PidFile("instance-%d" % n)
		self.on_server = None       # the server start this norns runs on
		self.on_event = None
		self.changes = 0
		self.state = STARTING
		self.alive = False
		self.is_ready = False
		self.wanted = None          # the script to run (a path), or None
		self.mods = None            # this norns' mods (NORNS_MODS), or None: the home's system.mods
		self.sent = None            # (instance_id, path) of the last load sent
		self.failed = None          # the script block's frame of a failure reported
		self.running = None         # the script block as read last (shm.read_script)
		self.wants = {d: {} for d in DEVICES}   # device -> {owner: expiry (monotonic) or None}
		self.plugged = set()
		self.plug_t = 0.0

	def __repr__(self):
		return "NornsInstance(%d, %s%s)" % (self.n, self.state, ", owned" if self.owned else "")

	def _event(self, event, data=None):
		self.changes += 1
		if self.on_event is not None:
			try:
				self.on_event(self, event, data)
			except Exception:
				log.exception("norns %d: the %s event's handler", self.n, event)

	# ---- the process --------------------------------------------------------------------------

	def env(self):
		env = dict(self.host.env, NORNS_INSTANCE=str(self.n), NORNS_HOME=self.host.home)
		if self.mods is not None:
			env["NORNS_MODS"] = ",".join(self.mods)
		if self.host.headless:
			env.update(NORNS_HEADLESS="1")
		return env

	def _start_process(self):
		self.pidfile.stop_leftover("norns %d (norns-run --instance)" % self.n)
		log.info("norns %d: starting", self.n)
		self.proc = subprocess.Popen([self.host.program, "--instance"], env=self.env(), stdout=self.host.output,
		                             stderr=self.host.output, stdin=subprocess.DEVNULL, start_new_session=True)
		self.pidfile.write(self.proc.pid)
		self.on_server = self.host.server_gen
		self.sent = None
		self._set_state(STARTING)

	def _stop_process(self):
		self.repl.close()
		_stop_process(self.proc, "norns %d" % self.n)
		self.proc = None
		self.pidfile.remove()

	def restart(self):
		"""The process again (owned only): the wanted script loads once it is ready"""
		if not self.owned:
			raise NornsHostError("norns %d isn't this host's" % self.n)
		self._stop_process()
		self.host._server_up()
		self._start_process()

	def current_mods(self):
		"""The mods this norns has on now: its own list as norns saved it (SYSTEM > MODS changes it;
		they load at the next start), else the home's shared one"""
		path = os.path.join(self.host.home, "dust", "data", "system.mods")
		if self.mods is not None:
			path += ".%d" % self.n
		try:
			text = open(path).read()
		except OSError:
			return list(self.mods or [])
		return re.findall(r'"([^"]+)"', text)

	@property
	def pid(self):
		if self.proc is not None:
			return self.proc.pid
		h = self.shm.header()
		return h["pid"] if h else None

	# ---- state --------------------------------------------------------------------------------

	def _set_state(self, state):
		if state != self.state:
			self.state = state
			self._event("state")

	@property
	def status_text(self):
		"""What a host shows while it waits: "starting", "starting SuperCollider", "loading <script>",
		"<script> failed", the script's name, "norns" (none), "failed" (norns' startup), "exited\""""
		if self.state != READY:
			return self.state
		path, state, _err = self.script
		name = os.path.splitext(os.path.basename(self.wanted or path or ""))[0]
		if self.wanted and not self._mine(self.running):
			return "loading " + name
		if state == "loading":
			return "loading " + name
		if state == "failed":
			return name + " failed"
		return name or "norns"

	@property
	def loading(self):
		"""status_text while norns starts or loads the wanted script, else None (a loading indicator)"""
		if self.state in (STARTING, STARTING_SC):
			return self.state
		t = self.status_text
		return t if t.startswith("loading ") else None

	@property
	def ready(self):
		return self.is_ready

	@property
	def script(self):
		"""(path, state, error) of the script norns runs: state "none", "loading", "running", "failed";
		path as the host gave it where it is the wanted one, else norns' (real) path"""
		r = self.running
		if not r:
			return None, "none", None
		state = SCRIPT_STATES.get(r["state"], "none")
		path = self.wanted if self._mine(r) else (r["real_path"] or r["path"] or None)
		err = ("see norns-%d.log in %s" % (self.n, self.host.home)) if state == "failed" else None
		return path, state, err

	def _mine(self, r):
		return bool(r and self.wanted and (r["path"] == names.norns_path(self.wanted, self.host.home)
		                                   or r["real_path"] == self.wanted))

	# ---- the script ---------------------------------------------------------------------------

	def load(self, path):
		"""Runs the script at path (in the home's dust/code, or anywhere): at once if norns is ready,
		else as soon as it is; not sent again while it loads or runs; a failure is reported once"""
		self.wanted = path
		self.sent = None
		self.failed = None
		self._load()
		self._event("state")

	def lua(self, code):
		"""Lua in matron (its REPL). True if sent"""
		return self.repl.send(code)

	def _load(self):
		if not self.wanted or not self.is_ready:
			return
		r = self.running
		if r is not None:
			if self._mine(r):
				if r["state"] == nshm.SCRIPT_ERROR and self.failed != r["frame"]:
					self.failed = r["frame"]
					log.error("norns %d: the script %s failed (norns-%d.log in %s)", self.n, self.wanted, self.n,
					          self.host.home)
					self._event("script_failed", self.wanted)
				return
			if r["state"] == nshm.SCRIPT_LOADING:
				return              # (norns loads another one now: then ours)
		if self.sent == (self.shm.instance_id, self.wanted):
			return
		if self.lua('norns.script.load("%s")' % names.lua_str(names.norns_path(self.wanted, self.host.home))):
			self.sent = (self.shm.instance_id, self.wanted)
		else:
			log.warning("norns %d: can't reach its REPL (port %d)", self.n, self.ports.ws)

	# ---- keys, encoders, controls --------------------------------------------------------------

	def osc(self, address, *args):
		try:
			self.udp.sendto(wire.osc(address, *args), ("127.0.0.1", self.ports.osc))
		except OSError as e:
			log.debug("norns %d OSC => %s", self.n, e)

	def key(self, n, z):
		"""K1..K3 down (z 1) or up (0)"""
		self.osc("/remote/key", int(n), int(z))

	def enc(self, n, delta):
		"""E1..E3 turned by delta detents"""
		if delta:
			self.osc("/remote/enc", int(n), int(delta))

	def set_param(self, pid, value):
		"""A script parameter (one of params.controls) to value. True if sent"""
		msg = self.params.message(pid, value)
		if msg is None:
			return False
		try:
			self.udp.sendto(msg, ("127.0.0.1", self.ports.osc))
		except OSError as e:
			log.debug("norns %d OSC => %s", self.n, e)
			return False
		return True

	def control(self, kind, n, value):
		"""An sn_control_t (wire.SN_*) to norns' window controls"""
		try:
			self.udp.sendto(wire.control(kind, n, value), ("127.0.0.1", self.ports.remote))
		except OSError as e:
			log.debug("norns %d control => %s", self.n, e)

	def crow_in(self, i, volts):
		"""The virtual crow's input i (1, 2) at volts"""
		self.control(wire.SN_CROW_IN, i, round(volts * 1000))

	def xy(self, axis, v):
		"""The X/Y pad: axis 0 X, 1 Y, v 0-1"""
		self.control(wire.SN_XY, axis + 1, round(min(1.0, max(0.0, v)) * 10000))

	def xy_map(self, slot, param_index):
		"""X/Y slot 1-6 (X1-3, Y1-3) moves the parameter with that index (the PARAMS block's P lines), 0 none"""
		self.control(wire.SN_XY_MAP, slot, param_index)

	def xy_depth(self, slot, amount):
		self.control(wire.SN_XY_DEPTH, slot, amount)

	def ask_params(self):
		"""norns writes the PARAMS block (the X/Y slots and parameters) again"""
		self.control(wire.SN_PARAMS, 0, 0)

	def want_device(self, device, owner, on=True, ttl=None):
		"""owner wants norns' virtual device ("crow") plugged (on) or no more; ttl: the want lapses after
		that many seconds unless renewed (a view that isn't told when it's hidden)"""
		if device not in DEVICES:
			raise ValueError("norns has no virtual %r here" % device)
		if on:
			self.wants[device][owner] = time.monotonic() + ttl if ttl else None
		else:
			self.wants[device].pop(owner, None)
		self._plug(force=on)

	def _plug(self, force=False):
		now = time.monotonic()
		wanted = set()
		for device, owners in self.wants.items():
			for owner, expiry in list(owners.items()):
				if expiry is not None and expiry < now:
					del owners[owner]
			if owners:
				wanted.add(device)
		for device in self.plugged - wanted:
			self.control(DEVICES[device], 1, 0)
		new = wanted - self.plugged
		self.plugged = wanted
		if not wanted or not (force or new or now - self.plug_t >= PLUG_S):
			return
		self.plug_t = now
		for device in wanted:
			self.control(DEVICES[device], 1, 1)

	# ---- polling -------------------------------------------------------------------------------

	def poll(self):
		"""Reads what changed and acts on it (the host's poll calls it)"""
		if self.owned and self.proc is not None and self.proc.poll() is not None:
			log.warning("norns %d: norns-run --instance ended (status %s)", self.n, self.proc.returncode)
			self.proc = None
			self.pidfile.remove()
			self._set_state(EXITED)
			self._event("exited")
		self._plug()
		alive, restarted = self.shm.attach()
		if restarted:
			self.params.reset()
			self.running = None
			self.sent = None
			self.failed = None
			self._event("restart")
		if alive != self.alive:
			self.alive = alive
			if not alive and not self.owned:
				self._set_state(EXITED)
		if not alive:
			ready = False
		else:
			h = self.shm.header()
			ready = h["state"] == nshm.STATE_READY
			self._set_state({nshm.STATE_READY: READY, nshm.STATE_FAILED: FAILED}.get(h["state"], STARTING_SC))
		if ready != self.is_ready:
			self.is_ready = ready
			self._event("ready")
		if not alive:
			return
		r = self.shm.read_script() if self.shm.changed(nshm.SCRIPT) or self.running is None else self.running
		if r != self.running:
			self.running = r
			self._event("script")
		self._load()
		script = os.path.splitext(os.path.basename(self.wanted or (r or {}).get("path") or ""))[0] or "norns"
		layout, values = self.params.update(self.shm, script)
		if layout:
			self._event("params")
		if values:
			self._event("values", values)

	def close(self):
		self.repl.close()
		self.udp.close()
		self.shm.close()


# ---- the host --------------------------------------------------------------------------------------

class NornsHost:
	"""The norns this host runs, on one shared SuperCollider server it starts with the first and stops
	after the last. home: NORNS_HOME (dust/code: the scripts). max_instances: the server's outputs,
	fixed when it starts. env: the environment the processes get (os.environ by default), with
	NORNS_HEADLESS=1 (headless), NORNS_MIDI=virtual and NORNS_AUTOCONNECT=0 unless env says otherwise.
	output: where norns-run's output goes (DEVNULL; its logs are in home)"""

	def __init__(self, home, max_instances=16, env=None, headless=True, program=names.PROGRAM,
	             output=subprocess.DEVNULL):
		self.home = os.path.abspath(home)
		self.max_instances = max(1, min(names.MAX_INSTANCES, int(max_instances)))
		self.env = dict(os.environ if env is None else env)
		self.env.setdefault("NORNS_MIDI", "virtual")
		self.env.setdefault("NORNS_AUTOCONNECT", "0")
		self.headless = headless
		self.program = program
		self.output = output
		self.server = None              # the norns-run --server process (subprocess.Popen)
		self.server_gen = 0             # counts the server's starts: an instance on an older one restarts
		self.server_t = 0.0
		self.server_pidfile = PidFile("server")
		self.owned = {}                 # n -> NornsInstance this host started
		self.attached = {}              # n -> NornsInstance attached to (another host's)

	@property
	def resources_dir(self):
		"""norns' resources (its fonts): the home's norns link (share/norns), else the installed share"""
		for d in (os.path.join(self.home, "norns", "resources"), "/usr/share/norns/resources",
		          "/usr/local/share/norns/resources"):
			if os.path.isdir(d):
				return d
		return os.path.join(self.home, "norns", "resources")

	# ---- the server ---------------------------------------------------------------------------

	def stop_leftovers(self):
		"""What an earlier host started and left running when it ended (its pid files): stopped"""
		for n in range(names.MAX_INSTANCES):
			if n not in self.owned:
				PidFile("instance-%d" % n).stop_leftover("norns %d (norns-run --instance)" % n)
		if self.server is None:
			self.server_pidfile.stop_leftover("SuperCollider server (norns-run --server)")

	def _server_up(self):
		if self.server is not None and self.server.poll() is None:
			return
		if self.server is None:
			pid = self.server_pidfile.running()
			if pid is not None:
				raise NornsHostError("norns' SuperCollider server (pid %d) is another running host's" % pid)
		env = dict(self.env, NORNS_HOME=self.home, NORNS_INSTANCES=str(self.max_instances), NORNS_MAIDEN="0")
		log.info("norns: starting the SuperCollider server for %d norns", self.max_instances)
		self.server = subprocess.Popen([self.program, "--server"], env=env, stdout=self.output, stderr=self.output,
		                               stdin=subprocess.DEVNULL, start_new_session=True)
		self.server_pidfile.write(self.server.pid)
		self.server_gen += 1
		self.server_t = time.monotonic()

	def _server_down(self):
		if self.owned:
			return
		_stop_process(self.server, "the SuperCollider server")
		self.server = None
		self.server_pidfile.remove()

	def _check_server(self):
		"""The server ended (scsynth died: norns-run --server ends then): started again, and every norns on
		the old one restarts (its engine was the old server's); their scripts load again once ready"""
		if not self.owned:
			return
		if self.server is None or self.server.poll() is not None:
			if time.monotonic() - self.server_t < SERVER_RETRY_S:
				return              # (it ended right after its start: not again and again)
			log.warning("norns' SuperCollider server ended: starting it again with the norns")
			self._server_up()
		for inst in self.owned.values():
			if inst.on_server != self.server_gen and inst.proc is not None:
				log.info("norns %d: restarting on the new SuperCollider server", inst.n)
				inst._stop_process()
				inst._start_process()

	# ---- instances ----------------------------------------------------------------------------

	def _taken(self):
		"""Instance numbers in use: this host's, a running norns' (its shm), another host's pid file"""
		taken = set(self.owned)
		for n in range(self.max_instances):
			if n in taken:
				continue
			r = nshm.NornsShm(instance=n)
			pf = PidFile("instance-%d" % n)
			try:
				if r.attach()[0] or (pf.running() is not None and pf.host_alive()):
					taken.add(n)
			finally:
				r.close()
		return taken

	def free_instance(self):
		taken = self._taken()
		return next((n for n in range(self.max_instances) if n not in taken), None)

	def start(self, instance=None, script=None, mods=None):
		"""A new norns (instance: its number, else the lowest free one), the server with the first;
		script: loaded once it is ready; mods: the names of the mods this norns loads (NORNS_MODS),
		None for the home's shared list. Raises NornsHostError when none is free or it is in use"""
		if not self.owned:
			self.stop_leftovers()
		if instance is None:
			instance = self.free_instance()
			if instance is None:
				raise NornsHostError("all %d norns of the server are in use" % self.max_instances)
		elif not 0 <= instance < self.max_instances:
			raise NornsHostError("norns %d: the server serves 0-%d" % (instance, self.max_instances - 1))
		elif instance in self._taken():
			raise NornsHostError("norns %d is in use" % instance)
		self._server_up()
		inst = NornsInstance(self, instance, owned=True)
		inst.mods = list(mods) if mods is not None else None
		self.owned[instance] = inst
		inst._start_process()
		if script:
			inst.load(script)
		return inst

	def stop(self, inst):
		"""Stops a norns this host started (the server after the last); one attached to is let go"""
		if self.owned.get(inst.n) is inst:
			del self.owned[inst.n]
			inst._stop_process()
			self._server_down()
		elif self.attached.get(inst.n) is inst:
			del self.attached[inst.n]
		inst.close()

	def stop_all(self):
		for inst in list(self.owned.values()) + list(self.attached.values()):
			self.stop(inst)
		self._server_down()

	def attach(self, instance):
		"""A running norns this host didn't start, to show and play (not to stop or restart)"""
		inst = self.owned.get(instance) or self.attached.get(instance)
		if inst is None:
			inst = self.attached[instance] = NornsInstance(self, instance, owned=False)
			inst.poll()
		return inst

	def instances(self):
		"""Every norns running (by its shared memory) or started by this host, InstanceInfo each"""
		out = []
		for n in range(names.MAX_INSTANCES):
			inst = self.owned.get(n)
			r = inst.shm if inst is not None else nshm.NornsShm(instance=n)
			try:
				if inst is None:
					r.t_check = 0
				alive = r.attach()[0] if inst is None else inst.alive
				if not alive and inst is None:
					continue
				h = r.header() if alive else None
				s = r.read_script() if alive else None
				out.append(InstanceInfo(
					instance=n, pid=(h["pid"] if h else inst.pid), owned=inst is not None,
					ready=bool(h and h["state"] == nshm.STATE_READY),
					state=inst.state if inst is not None else {nshm.STATE_READY: READY, nshm.STATE_FAILED: FAILED}.get(
						h["state"], STARTING_SC),
					script=(s["real_path"] or s["path"] or None) if s else None,
					script_state=SCRIPT_STATES.get(s["state"], "none") if s else "none"))
			finally:
				if inst is None:
					r.close()
		return out

	def poll(self):
		"""Call it ~10 times a second: the server and the norns' restarts, scripts, events, parameters"""
		self._check_server()
		for inst in list(self.owned.values()) + list(self.attached.values()):
			try:
				inst.poll()
			except (ValueError, TypeError, OSError) as e:      # (a file remapped meanwhile: the next poll)
				log.debug("norns %d poll => %s", inst.n, e)
