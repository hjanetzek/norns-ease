# The scripts in a norns home's dust/code, as norns' SELECT lists them: each folder's main script
# (<folder>.lua) first, then its others.

import os


class Script:
	__slots__ = ("name", "path", "folder", "main", "description")

	def __init__(self, name, path, folder, main, description):
		self.name, self.path, self.folder, self.main, self.description = name, path, folder, main, description

	def __repr__(self):
		return "Script(%r, %r)" % (self.name, self.path)


def description(path, lines=8):
	"""The script's leading comment lines ("-- name\\n-- what it does"), as norns shows them"""
	out = []
	try:
		with open(path, encoding="utf-8", errors="replace") as f:
			for line in f:
				line = line.strip()
				if not line.startswith("--"):
					if out or line:
						break
					continue
				text = line.lstrip("-").strip()
				if text.startswith("[[") or text.startswith("]]"):
					continue
				out.append(text)
				if len(out) >= lines:
					break
	except OSError:
		return ""
	return "\n".join(out).strip()


def folders(home):
	"""dust/code's folders with scripts: [(name, path)], by name"""
	code = os.path.join(home, "dust", "code")
	out = []
	try:
		for name in sorted(os.listdir(code), key=str.lower):
			path = os.path.join(code, name)
			try:
				if os.path.isdir(path) and any(f.endswith(".lua") for f in os.listdir(path)):
					out.append((name, path))
			except OSError:
				continue
	except OSError:
		pass
	return out


def folder_scripts(path):
	"""A folder's scripts: the main one (<folder>.lua) first, then the others by name"""
	name = os.path.basename(path.rstrip("/"))
	try:
		files = sorted((f for f in os.listdir(path) if f.endswith(".lua")), key=str.lower)
	except OSError:
		return []
	files.sort(key=lambda f: f != name + ".lua")
	out = []
	for f in files:
		p = os.path.join(path, f)
		main = f == name + ".lua"
		out.append(Script(name if main else "%s/%s" % (name, f[:-4]), p, name, main, description(p)))
	return out


def list_scripts(home):
	"""Every script in home's dust/code"""
	out = []
	for _name, path in folders(home):
		out.extend(folder_scripts(path))
	return out
