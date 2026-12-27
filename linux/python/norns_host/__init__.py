# norns_host: what a host of norns (norns-ease's Linux port) needs, for any host (ease-mpe, zynthian):
# standard library only, no threads, no Qt (display: Qt only when drawing).
#
#   names     ports, JACK names, file paths of instance N (in one place)
#   host      NornsHost / NornsInstance: the processes (a shared SuperCollider server, a norns per
#             instance), the script's load, events, keys / encoders / controls; instances()
#   shm       the reader of a norns' shared memory (plugin/noodles_shm.h)
#   params    a script's parameters (the PRMV block) as a plain model
#   scripts   the scripts in a home's dust/code (list_scripts)
#   wire      what is sent: the REPL websocket, OSC, sn_control_t
#   display   the screen's display list: decode, and replay with Qt (linux/display-list.md)
#   testing   fakes of a norns for tests (FakeNorns, FakeRepl, a fake norns-run)

from .names import (ports, jack_ports, shm_path, surface_path, norns_path, lua_str,  # noqa: F401
                    OSC_PORT, WS_PORT, REMOTE_PORT)
from .host import NornsHost, NornsInstance, NornsHostError, InstanceInfo  # noqa: F401
from .params import Params  # noqa: F401
from .scripts import list_scripts, Script  # noqa: F401
from .shm import NornsShm  # noqa: F401

__all__ = ["NornsHost", "NornsInstance", "NornsHostError", "InstanceInfo", "Params", "NornsShm", "list_scripts",
           "Script", "ports", "jack_ports", "shm_path", "surface_path", "norns_path", "lua_str"]
