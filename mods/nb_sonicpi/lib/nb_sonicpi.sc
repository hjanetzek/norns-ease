// nb_sonicpi: Sonic Pi's synths as nb voices (the SC side of mods/nb_sonicpi, lib/mod.lua).
//
// SPDX-License-Identifier: GPL-3.0-or-later (this file; the sounds: see README.md)
//
// One SonicPiPlayer (sc/engines/Engine_SonicPi.sc) per norns, whichever engine its script runs:
// made when that norns first sends /nb_sonicpi/..., in that norns' audio context (at the head of
// its og group: after the engine's xg, into its out_b), freed by /nb_sonicpi/free (the mod sends it
// after each script's cleanup) or when that norns ends (/engine/kill). The norns a message comes
// from is the port it came in on (norns N sends to sclang's port + 10 * N), so several norns on one
// server each play into their own outputs.
//
// Messages (opts: one string "key value key value ...", as Engine_SonicPi's):
//   /nb_sonicpi/init                      makes this norns' player (the mod: when a voice is
//                                         first used; otherwise the first note does)
//   /nb_sonicpi/note_on  id synth opts    a held note on <synth>_gated
//   /nb_sonicpi/note_set id opts
//   /nb_sonicpi/note_off id
//   /nb_sonicpi/fx slot name opts         slot 1..4, name "none" frees it
//   /nb_sonicpi/fx_set slot opts
//   /nb_sonicpi/stop                      every note goes (not the FX)
//   /nb_sonicpi/verbose 0/1
//   /nb_sonicpi/free                      the player goes
NB_SonicPi {
	// norns index -> (context:, player:, queue:): queue holds what came while the player was made
	classvar entries;

	*initClass {
		entries = IdentityDictionary.new;
		StartUp.add {
			var parse = SonicPiPlayer.parse(_);
			this.add(\init, { });
			this.add(\note_on, { arg p, msg; p.noteOn(msg[1].asInteger, msg[2].asString, parse.(msg[3])) });
			this.add(\note_set, { arg p, msg; p.noteSet(msg[1].asInteger, parse.(msg[2])) });
			this.add(\note_off, { arg p, msg; p.noteOff(msg[1].asInteger) });
			this.add(\fx, { arg p, msg; p.setFx(msg[1].asInteger - 1, msg[2].asString, parse.(msg[3])) });
			this.add(\fx_set, { arg p, msg; p.fxSet(msg[1].asInteger - 1, parse.(msg[2])) });
			this.add(\stop, { arg p; p.stop });
			this.add(\verbose, { arg p, msg; p.verbose = msg[1].asInteger != 0 });
			OSCdef(\nb_sonicpi_free, { arg msg, time, addr, recvPort;
				this.index(recvPort) !? { arg i; this.free(i) };
			}, '/nb_sonicpi/free');
			// the norns ends: its audio context goes after this (CroneInstance.stop)
			OSCdef(\nb_sonicpi_kill, { arg msg, time, addr, recvPort;
				this.index(recvPort) !? { arg i; this.free(i) };
			}, '/engine/kill');
		}
	}

	// an OSCdef on /nb_sonicpi/<cmd> that calls func.(player, msg) with the sending norns' player
	*add { arg cmd, func;
		OSCdef(("nb_sonicpi_" ++ cmd).asSymbol, { arg msg, time, addr, recvPort;
			this.index(recvPort) !? { arg i; this.with(i, { arg p; func.(p, msg) }) };
		}, ("/nb_sonicpi/" ++ cmd).asSymbol);
	}

	// the norns whose port this is (sclang's + 10 * N), nil if none
	*index { arg recvPort;
		var i = recvPort - NetAddr.langPort;
		if(i < 0 or: { i % 10 != 0 } or: { Crone.instance(i div: 10).isNil }, {
			postln("nb_sonicpi: a message on port " ++ recvPort ++ ", no norns' port");
			^nil
		});
		^i div: 10
	}

	// func.(player) with norns i's player, made if there is none (in a routine: what comes
	// meanwhile waits)
	*with { arg i, func;
		var context = Crone.instance(i).context, e = entries[i];
		if(context.isNil, { postln("nb_sonicpi: norns " ++ i ++ " has no audio context"); ^nil });
		// a new norns on this slot (the one before ended without /engine/kill reaching here)
		if(e.notNil and: { e[\context] !== context }, { this.free(i); e = nil });
		if(e.isNil, {
			e = IdentityDictionary[\context -> context, \queue -> List[func]];
			entries[i] = e;
			fork {
				var p = SonicPiPlayer(context, context.og, \addToHead, "nb_sonicpi");
				if(entries[i] === e, {
					e[\player] = p;
					e[\queue].do({ arg f; f.(p) });
					e[\queue] = nil;
					postln("nb_sonicpi: norns " ++ i ++ ": a player");
				}, { p.free });
			};
			^nil
		});
		if(e[\player].isNil, { e[\queue].add(func) }, { func.(e[\player]) });
	}

	*free { arg i;
		var e = entries.removeAt(i);
		if(e.notNil, {
			e[\player] !? { arg p; p.free; postln("nb_sonicpi: norns " ++ i ++ ": its player goes") };
		});
	}
}
