# A script's parameters as norns publishes them (the PRMV block): a plain model for a host's controls.
#
#   params = Params()
#   params.update(shm, script_name)  -> (layout_changed, ids whose value or text changed)
#   params.controls                  the script's parameters a host can turn, each a dict: id, name,
#                                    section, type, min, max (finite), default, step, options, record
#   params.value(id), params.text(id, value)
#   params.message(id, value)        the OSC message that sets it (a double on the parameter's step)

import math
import os

from . import wire

TURNABLE = ("number", "option", "control", "taper", "binary", "trigger")
FINITE = 96.0               # what -inf / inf (norns' dB controls) become
UNNAMED = ("", "separator", "group")    # what norns calls a separator / group it was given no name


def sections(params, script="norns"):
	"""Each parameter's section name, by id(param): norns' separators and groups aren't records, so a gap
	in the parameters' index is where one began. A section norns names (its separator's or group's name)
	keeps it (numbered when it comes again); an unnamed one is named after its parameters' common prefix
	("1vol", "1pan" -> "<script> 1"), else the script's name (numbered from the second such section)"""
	runs, prev = [], None
	for p in params:
		if prev is None or p["group"] != prev["group"] or p["index"] != prev["index"] + 1:
			runs.append([])
		runs[-1].append(p)
		prev = p
	names, used, unnamed = {}, {}, 0
	for run in runs:
		group = run[0]["group"]
		if group.strip().lower() not in UNNAMED:
			name = group
		else:
			unnamed += 1
			prefix = os.path.commonprefix([q["name"].lower() for q in run]) if len(run) > 1 else ""
			prefix = prefix.rstrip(" _-:.").strip()
			if len(prefix) >= 3 and any(c.isalpha() for c in prefix):
				name = prefix
			elif prefix:
				name = "%s %s" % (script, prefix)
			else:
				name = script if unnamed == 1 else "%s %d" % (script, unnamed)
		used[name] = used.get(name, 0) + 1
		if used[name] > 1:
			name = "%s %d" % (name, used[name])
		for q in run:
			names[id(q)] = name
	return names


def finite(v, default):
	if v is None:
		return default
	return v if math.isfinite(v) else math.copysign(FINITE, v)


class Params:
	def __init__(self):
		self.layout = []            # every record (parse_prmv_layout's dicts), the system's too
		self.controls = []          # the script's turnable parameters, with section, record, finite min / max
		self.by_id = {}             # id -> its dict in controls
		self.values = {}            # id -> (value, text) as norns gave them last
		self.gens = []              # each record's gen last taken
		self.layout_frame = None
		self.values_frame = None

	def reset(self):
		"""norns restarted: everything is read again"""
		self.layout_frame = self.values_frame = None

	def update(self, shm, script="norns"):
		"""Reads what moved: (layout_changed, [ids with a new value or text])"""
		frames = shm.prmv_frames()
		if frames is None:
			return False, []
		changed_layout = False
		if frames[0] != self.layout_frame:
			got = shm.read_prmv_layout()
			if got is not None:
				self.layout_frame = got[0]
				self.set_layout(got[1], script)
				self.values_frame = None
				changed_layout = True
		changed = []
		if frames[1] != self.values_frame:
			got = shm.read_prmv_values()
			if got is not None:
				self.values_frame = got[0]
				changed = self.set_values(got[1])
		return changed_layout, changed

	def set_layout(self, params, script="norns"):
		names = sections([p for p in params if p["owner"] == "script"], script)
		controls, seen = [], set()
		for i, p in enumerate(params):
			if p["owner"] != "script" or p["type"] not in TURNABLE or not p["id"] or p["id"] in seen:
				continue
			seen.add(p["id"])
			c = dict(p, record=i, section=names.get(id(p)) or "Params")
			if p["type"] == "option" and p["options"]:
				c["min"], c["max"] = 1.0, float(len(p["options"]))
			elif p["type"] in ("binary", "trigger"):
				c["min"], c["max"] = 0.0, 1.0
			else:
				c["min"], c["max"] = finite(p["min"], 0.0), finite(p["max"], 1.0)
			if c["default"] is not None and not math.isfinite(c["default"]):
				c["default"] = None
			if not (c["step"] and math.isfinite(c["step"]) and c["step"] > 0):
				c["step"] = None
			controls.append(c)
		self.layout, self.controls = params, controls
		self.by_id = {c["id"]: c for c in controls}
		self.values, self.gens = {}, []

	def set_values(self, values):
		"""New values: the ids whose record's gen moved"""
		if len(self.gens) != len(values):
			self.gens = [None] * len(values)
		by_record = {c["record"]: c["id"] for c in self.controls}
		changed = []
		for i, (gen, value, text) in enumerate(values):
			if gen == self.gens[i]:
				continue
			self.gens[i] = gen
			pid = by_record.get(i)
			if pid is not None:
				self.values[pid] = (value, text)
				changed.append(pid)
		return changed

	def value(self, pid):
		got = self.values.get(pid)
		return got[0] if got else None

	def text(self, pid, value=None):
		"""norns' own text (params:string()) while the value is the one it gave it for, else None"""
		got = self.values.get(pid)
		if got is None or (value is not None and abs(got[0] - value) >= 1e-9):
			return None
		return got[1]

	def wire_value(self, pid, value):
		"""The value as it goes to norns: a trigger 1, else on the parameter's step (no float noise in
		its text: 17 not 17.0000016)"""
		c = self.by_id.get(pid)
		if c is None:
			return None
		if c["type"] == "trigger":
			return 1.0
		value = float(value)
		if c["step"]:
			value = round(value / c["step"]) * c["step"]
		return round(value, 9)

	def message(self, pid, value):
		"""The OSC message setting the parameter, or None (not one of the controls)"""
		v = self.wire_value(pid, value)
		return None if v is None else wire.osc("/param/" + pid, v)
