// Engine_SonicPi: Sonic Pi's synths, FX and samples, played from a norns script (a prototype).
//
// SPDX-License-Identifier: GPL-3.0-or-later (this file). The SynthDefs, samples and buffers it
// plays are Sonic Pi's, under their own licences (Sonic Pi's LICENSE.md: MIT, GPL-3, EPL-2.0 or
// GPL-2.0+ with Classpath exception; samples CC0; sc808 "permission for free use", left out with
// NORNS_SONICPI_SC808=0).
//
// The sounds are Sonic Pi's compiled SynthDefs (etc/synthdefs/compiled and compiled/gated), its
// samples (etc/samples/*.flac) and its rand-stream.wav (etc/buffers), in one directory:
//   $NORNS_SONICPI (default: $HOME/norns/sonicpi, the norns' share) with synthdefs/ (+ gated/),
//   samples/, buffers/.
// What Sonic Pi's Ruby server does before it starts a synth is done here: only the opts given are
// sent (the SynthDef's defaults apply to the rest), `pitch` is added to the note, `slide` fills the
// unset *_slide opts, `duration` sets sustain, rand_buf where a def has it. Every sound goes through
// Sonic Pi's run mixer (basic_mixer at 0.3) and a copy of its main mixer (sonicpi_main, Limiter
// instead of SuperSonic's SPLimiter2), into this norns' outputs. Times are in seconds (Sonic Pi at
// 60 bpm); notes are MIDI numbers.
//
// Commands (opts: one string "key value key value ..."):
//   synth(name, opts)           a synth ("tb303", "prophet", "sc808_bassdrum", ...)
//   use_synth(name)             the synth of play / play_opts
//   synth_defaults(opts)        opts for every synth that doesn't give them (use_synth_defaults)
//   play(note), play_opts(note, opts)
//   sample(name, opts)          "bd_haus" -> samples/bd_haus.flac, or a path with a '/'
//   note_on(id, name, opts), note_set(id, opts), note_off(id)   the gated defs: held notes
//   fx(slot, name, opts)        slot 1..4: "reverb", "echo", ... ("none" frees it); in series
//   fx_set(slot, opts)
//   volume(amp), drive(pre_amp) the main mixer
//   bpm(bpm)                    for beat_stretch / pitch_stretch (beats at this tempo); default 60
//   stop()                      frees every synth (not the FX)
//   verbose(0/1)                posts each trigger in sclang's log

// the server-wide part: SynthDefs are shared by name, loaded once
SonicPiDefs {
	classvar <loaded = false;
	// def name without "sonic-pi-" -> IdentityDictionary control -> default
	classvar <controls;

	// not loaded: need another audio input or output than the norns' own, or parts of Sonic Pi's
	// studio the engine replaces (mixer, scope, monitor, recorder)
	classvar skip = #["mixer", "scope", "amp_stereo_monitor", "server-info", "live_audio", "live_audio_mono",
		"live_audio_stereo", "link_audio_stereo", "sound_in", "sound_in_stereo", "fx_sound_out",
		"fx_sound_out_stereo", "fx_record", "fx_scope_out"];

	*dir { ^"NORNS_SONICPI".getenv ? ("HOME".getenv ++ "/norns/sonicpi") }

	// in a routine. true when the defs are on the server
	*load { arg server;
		var dir = this.dir, files, old = List.new;
		var with808 = "NORNS_SONICPI_SC808".getenv != "0";
		if(loaded, { ^true });
		files = (dir +/+ "synthdefs/*.scsyndef").pathMatch ++ (dir +/+ "synthdefs/gated/*.scsyndef").pathMatch;
		if(files.isEmpty, {
			postln("SonicPi: ERROR no Sonic Pi SynthDefs in " ++ dir ++ "/synthdefs: install the package norns-sonicpi-assets (or set NORNS_SONICPI)");
			^false
		});
		controls = IdentityDictionary.new;
		files.do({ arg path;
			var name = path.basename.splitext[0].replace("sonic-pi-", "");
			var ctl;
			if(skip.includesEqual(name).not && (with808 || name.beginsWith("sc808").not), {
				ctl = this.readControls(path);
				if(ctl.isNil, { old.add(name) }, {
					controls[name.asSymbol] = ctl;
					server.sendMsg(\d_load, path);
				});
			});
		});
		// scsynth reads SynthDef files up to version 2 before 3.15: fx_autotuner, fx_flanger and
		// fx_ping_pong are version 3
		if(old.notEmpty, { postln("SonicPi: not loaded (SynthDef version " ++ this.maxVersion ++ " at most on SuperCollider "
			++ Main.version ++ "): " ++ old.join(" ")) });
		this.sendMain(server);
		server.sync;
		postln("SonicPi: " ++ controls.size ++ " Sonic Pi SynthDefs loaded from " ++ dir);
		loaded = true;
		^true
	}

	// the SynthDef file versions this SuperCollider's scsynth reads (3 from 3.15 on)
	*maxVersion { ^if(Main.versionAtLeast(3, 15), { 3 }, { 2 }) }

	// the controls and their defaults from a SynthDef file, nil for a version the server can't read
	*readControls { arg path;
		var file = File(path, "rb"), result;
		if(file.isOpen.not, { ^nil });
		result = try { this.parseControls(file) } { nil };
		file.close;
		^result
	}

	*parseControls { arg file;
		var version, int, params, names = IdentityDictionary.new;
		if(file.getInt32 != 0x53436766, { ^nil }); // "SCgf"
		version = file.getInt32;
		if(version > this.maxVersion, { ^nil });
		int = if(version >= 2, { { file.getInt32 } }, { { file.getInt16 } });
		file.getInt16; // number of defs: one in each of Sonic Pi's files
		if(version >= 3, { file.getInt32 }); // the def's size
		file.getPascalString; // its name
		file.seek(int.value * 4, 1); // constants
		params = Array.fill(int.value, { file.getFloat });
		int.value.do({
			var name = file.getPascalString.asSymbol, index = int.value;
			if(names[name].isNil, { names[name] = params[index] });
		});
		^names
	}

	// Sonic Pi's main mixer (mixer.scd) without its scope and with Limiter, reading in_bus and adding
	// to out_bus (a norns' outputs) instead of replacing bus 0
	*sendMain { arg server;
		SynthDef(\sonicpi_main, {
			arg in_bus = 0, out_bus = 0,
			pre_amp = 1, pre_amp_slide = 0.02, pre_amp_slide_shape = 1, pre_amp_slide_curve = 0,
			amp = 1, amp_slide = 0.02, amp_slide_shape = 1, amp_slide_curve = 0,
			hpf = 22, hpf_bypass = 0, hpf_slide = 0.02, hpf_slide_shape = 1, hpf_slide_curve = 0,
			lpf = 136, lpf_bypass = 0, lpf_slide = 0.02, lpf_slide_shape = 1, lpf_slide_curve = 0,
			force_mono = 0, invert_stereo = 0, limiter_bypass = 0, leak_dc_bypass = 0;
			var l, r, mono, mono_l, mono_r, pre_amp_v, amp_v, hpf_freq, lpf_freq, limited;

			pre_amp_v = VarLag.kr(pre_amp, pre_amp_slide, pre_amp_slide_curve, pre_amp_slide_shape);
			amp_v = Clip.kr(VarLag.kr(amp, amp_slide, amp_slide_curve, amp_slide_shape), 0, 1);
			hpf_freq = VarLag.kr(hpf, hpf_slide, hpf_slide_curve, hpf_slide_shape).midicps;
			lpf_freq = Clip.kr(VarLag.kr(lpf, lpf_slide, lpf_slide_curve, lpf_slide_shape), 0, 135.5).midicps;

			l = Sanitize.ar(In.ar(in_bus)) * pre_amp_v;
			r = Sanitize.ar(In.ar(in_bus + 1)) * pre_amp_v;
			l = Select.ar(hpf_bypass, [HPF.ar(l, hpf_freq), l]);
			r = Select.ar(hpf_bypass, [HPF.ar(r, hpf_freq), r]);
			l = Select.ar(lpf_bypass, [LPF.ar(l, lpf_freq), l]);
			r = Select.ar(lpf_bypass, [LPF.ar(r, lpf_freq), r]);

			mono = (l + r) / 2;
			mono_l = Select.ar(force_mono, [l, mono]);
			mono_r = Select.ar(force_mono, [r, mono]);
			l = Select.ar(invert_stereo, [mono_l, mono_r]);
			r = Select.ar(invert_stereo, [mono_r, mono_l]);
			l = Select.ar(leak_dc_bypass, [LeakDC.ar(l), l]);
			r = Select.ar(leak_dc_bypass, [LeakDC.ar(r), r]);

			l = LPF.ar(HPF.ar(l, 10), 20500);
			r = LPF.ar(HPF.ar(r, 10), 20500);
			// Sonic Pi 4's limiter (studio.clj), one per channel
			limited = Limiter.ar([l, r], 0.99, 0.01);
			l = Select.ar(limiter_bypass, [limited[0], l]);
			r = Select.ar(limiter_bypass, [limited[1], r]);

			Out.ar(out_bus, [l * amp_v, r * amp_v].clip2(1));
		}).send(server);
	}
}

Engine_SonicPi : CroneEngine {
	classvar numSlots = 4;
	// sound.rb's simple_sampler_args: a sample with only these opts plays on the basic players
	classvar simpleSampleArgs = #[\amp, \amp_slide, \amp_slide_shape, \amp_slide_curve, \pan, \pan_slide,
		\pan_slide_shape, \pan_slide_curve, \cutoff, \cutoff_slide, \cutoff_slide_shape, \cutoff_slide_curve,
		\lpf, \lpf_slide, \lpf_slide_shape, \lpf_slide_curve, \hpf, \hpf_slide, \hpf_slide_shape,
		\hpf_slide_curve, \rate, \slide, \beat_stretch, \rpitch, \attack, \decay, \sustain, \release,
		\attack_level, \decay_level, \sustain_level, \env_curve];

	var ready = false, dir;
	var synthGroup, fxGroups, mixGroup;
	var fxBuses, runBus, mainBus, silentBus, synthOut;
	var mixer, main, randBuf;
	var fxNodes, fxKill, notes, samples, waiting;
	var currentSynth = "beep", synthDefaults, bpm = 60, verbose = false;

	*new { arg context, doneCallback;
		^super.new(context, doneCallback);
	}

	alloc {
		var server = context.server;
		dir = SonicPiDefs.dir;
		ready = SonicPiDefs.load(server);

		// synths -> FX slots 1..4 (those in use) -> run mixer -> main mixer -> the norns' outputs
		synthGroup = Group.tail(context.xg);
		fxGroups = Array.fill(numSlots, { Group.tail(context.xg) });
		mixGroup = Group.tail(context.xg);
		fxBuses = Array.fill(numSlots, { Bus.audio(server, 2) });
		runBus = Bus.audio(server, 2);
		mainBus = Bus.audio(server, 2);
		// nobody writes it: a replaced FX reads it while its tail fades
		silentBus = Bus.audio(server, 2);
		synthOut = runBus.index;
		fxNodes = Array.newClear(numSlots);
		fxKill = Array.newClear(numSlots);
		notes = Dictionary.new;
		samples = Dictionary.new;
		waiting = Dictionary.new;
		synthDefaults = IdentityDictionary.new;

		if(ready, {
			randBuf = Buffer.read(server, dir +/+ "buffers/rand-stream.wav");
			server.sync;
			mixer = Synth.tail(mixGroup, 'sonic-pi-basic_mixer', [\in_bus, runBus.index, \out_bus, mainBus.index, \amp, 0.3]);
			main = Synth.tail(mixGroup, \sonicpi_main, [\in_bus, mainBus.index, \out_bus, context.out_b.index]);
		});

		this.addCommand("synth", "ss", { arg msg; this.playSynth(msg[1].asString, this.parse(msg[2])) });
		this.addCommand("use_synth", "s", { arg msg;
			var name = msg[1].asString;
			if(this.check(name), { currentSynth = name });
		});
		this.addCommand("synth_defaults", "s", { arg msg; synthDefaults = this.parse(msg[1]) });
		this.addCommand("play", "f", { arg msg; this.playSynth(currentSynth, IdentityDictionary[\note -> msg[1]]) });
		this.addCommand("play_opts", "fs", { arg msg;
			this.playSynth(currentSynth, this.parse(msg[2]).put(\note, msg[1]));
		});
		this.addCommand("sample", "ss", { arg msg; this.playSample(msg[1].asString, this.parse(msg[2])) });
		this.addCommand("note_on", "iss", { arg msg; this.noteOn(msg[1], msg[2].asString, this.parse(msg[3])) });
		this.addCommand("note_set", "is", { arg msg;
			notes[msg[1]] !? { arg node; node.set(*this.resolve(node.defName.asString.replace("sonic-pi-", ""), this.parse(msg[2]), false)) };
		});
		this.addCommand("note_off", "i", { arg msg;
			notes.removeAt(msg[1]) !? { arg node; node.set(\gate, 0) };
		});
		this.addCommand("fx", "iss", { arg msg; this.setFx(msg[1] - 1, msg[2].asString, this.parse(msg[3])) });
		this.addCommand("fx_set", "is", { arg msg;
			var slot = msg[1] - 1, node = fxNodes[slot];
			if(node.notNil, {
				node.set(*this.resolve(node.defName.asString.replace("sonic-pi-", ""), this.parse(msg[2]), false));
				this.report("fx_set " ++ msg[1] ++ " " ++ msg[2]);
			});
		});
		this.addCommand("volume", "f", { arg msg; main !? { main.set(\amp, msg[1]) } });
		this.addCommand("drive", "f", { arg msg; main !? { main.set(\pre_amp, msg[1]) } });
		this.addCommand("bpm", "f", { arg msg; bpm = msg[1].max(1) });
		this.addCommand("stop", "", { arg msg; synthGroup.freeAll; notes.clear });
		this.addCommand("verbose", "i", { arg msg; verbose = msg[1] != 0 });
	}

	// "key value key value" -> IdentityDictionary, values as floats (true/false as 1/0)
	parse { arg str;
		var words = str.asString.split($ ).reject(_.isEmpty), opts = IdentityDictionary.new;
		words.pairsDo({ arg k, v;
			opts[k.asSymbol] = switch(v, "true", { 1.0 }, "false", { 0.0 }, { v.asFloat });
		});
		^opts
	}

	// the assets are there and the def exists
	check { arg name;
		if(ready.not, {
			postln("SonicPi: ERROR no Sonic Pi assets in " ++ dir ++ ": install the package norns-sonicpi-assets (or set NORNS_SONICPI)");
			^false
		});
		if(SonicPiDefs.controls[name.asSymbol].isNil, {
			postln("SonicPi: ERROR unknown synth, sample player or FX: " ++ name
				++ if(name.beginsWith("sc808"), { " (the SC-808 drums: the package norns-sonicpi-assets-sc808)" }, { "" }));
			^false
		});
		^true
	}

	report { arg str;
		if(verbose, { postln("SonicPi[" ++ context.instance.index ++ "]: " ++ str) });
	}

	// what sound.rb does to the opts before /s_new: a flat [key, value, ...] array. start: not a
	// /n_set (out_bus, rand_buf)
	resolve { arg name, opts, start = true;
		var ctl = SonicPiDefs.controls[name.asSymbol], args;
		opts = opts.copy;
		if(opts[\pitch].notNil && ctl[\note].notNil, {
			opts[\note] = (opts[\note] ? ctl[\note]) + opts.removeAt(\pitch);
		});
		opts.removeAt(\slide) !? { arg slide;
			ctl.keysDo({ arg k; if(k.asString.endsWith("_slide") && opts[k].isNil, { opts[k] = slide }) });
		};
		opts.removeAt(\duration) !? { arg duration;
			if(opts[\sustain].isNil, {
				opts[\sustain] = max(0, duration - [\attack, \decay, \release].sum({ arg k; opts[k] ? ctl[k] ? 0 }));
			});
		};
		if(start, {
			if(ctl[\rand_buf].notNil, { opts[\rand_buf] = randBuf.bufnum });
			opts[\out_bus] = synthOut;
		});
		args = Array.new(opts.size * 2);
		opts.keysValuesDo({ arg k, v; args.add(k).add(v.asFloat) });
		^args
	}

	playSynth { arg name, opts;
		var args;
		if(this.check(name).not, { ^nil });
		synthDefaults.keysValuesDo({ arg k, v; if(opts[k].isNil, { opts[k] = v }) });
		args = this.resolve(name, opts);
		this.report("synth " ++ name ++ " " ++ args);
		^Synth.tail(synthGroup, "sonic-pi-" ++ name, args);
	}

	noteOn { arg id, name, opts;
		var node, gated = name ++ "_gated";
		if(this.check(gated).not, { ^nil });
		notes.removeAt(id) !? { arg old; old.set(\gate, 0) };
		synthDefaults.keysValuesDo({ arg k, v; if(opts[k].isNil, { opts[k] = v }) });
		node = Synth.tail(synthGroup, "sonic-pi-" ++ gated, this.resolve(gated, opts));
		node.onFree({ if(notes[id] === node, { notes.removeAt(id) }) });
		notes[id] = node;
		this.report("note_on " ++ id ++ " " ++ gated);
	}

	playSample { arg name, opts;
		var path, buf;
		if(ready.not, { ^this.check(name) });
		buf = samples[name];
		if(buf.notNil and: { buf.numChannels.notNil }, { ^this.startSample(name, buf, opts) });
		// loaded on first use; what comes while it loads plays when it's there
		if(buf.isNil, {
			path = if(name.includes($/), { name }, { dir +/+ "samples" +/+ name ++ ".flac" });
			if(File.exists(path).not, { postln("SonicPi: ERROR no sample " ++ path); ^nil });
			waiting[name] = List.new;
			samples[name] = Buffer.read(context.server, path, action: { arg b;
				waiting.removeAt(name).do({ arg o; this.startSample(name, b, o) });
			});
		});
		waiting[name].add(opts);
	}

	startSample { arg name, buf, opts;
		var player, args, dur = buf.numFrames / buf.sampleRate;
		// the players by sound.rb's rule: the basic ones if only simple opts are given
		player = if(opts.keys.every({ arg k; simpleSampleArgs.includes(k) }), { "basic_" }, { "" })
			++ if(buf.numChannels == 1, { "mono_player" }, { "stereo_player" });
		opts.removeAt(\beat_stretch) !? { arg beats;
			opts[\rate] = (1 / beats) * (opts[\rate] ? 1) * (bpm / (60 / dur));
		};
		opts.removeAt(\pitch_stretch) !? { arg beats;
			var rate = (1 / beats) * (bpm / (60 / dur));
			opts[\pitch] = (opts[\pitch] ? 0) - rate.ratiomidi;
			opts[\rate] = rate * (opts[\rate] ? 1);
		};
		opts.removeAt(\rpitch) !? { arg semis; opts[\rate] = semis.midiratio * (opts[\rate] ? 1) };
		args = this.resolve(player, opts) ++ [\buf, buf.bufnum];
		this.report("sample " ++ name ++ " (" ++ player ++ ") " ++ args);
		Synth.tail(synthGroup, "sonic-pi-" ++ player, args);
	}

	// how long Sonic Pi keeps a replaced FX for its tail (synthinfo.rb's kill_delay)
	killDelay { arg name, opts;
		var ctl = SonicPiDefs.controls[name.asSymbol];
		^switch(name,
			"fx_reverb", { min((opts[\room] ? ctl[\room]) * 10 + 1, 11) },
			"fx_gverb", { opts[\release] ? ctl[\release] },
			"fx_echo", { opts[\decay] ? ctl[\decay] },
			{ 1 });
	}

	setFx { arg slot, name, opts;
		var old, fxName = "fx_" ++ name;
		if(slot < 0 || slot >= numSlots, { postln("SonicPi: ERROR fx slot " ++ (slot + 1) ++ ": 1.." ++ numSlots); ^nil });
		if(name != "none" and: { this.check(fxName).not }, { ^nil });
		old = fxNodes[slot];
		// the replaced FX hears nothing more and is freed when its tail is over
		if(old.notNil, {
			old.set(\in_bus, silentBus.index);
			SystemClock.sched(fxKill[slot], { if(old.isPlaying, { old.free }); nil });
		});
		fxNodes[slot] = nil;
		context.server.makeBundle(nil, {
			if(name != "none", {
				fxNodes[slot] = Synth.head(fxGroups[slot], "sonic-pi-" ++ fxName,
					this.resolve(fxName, opts) ++ [\in_bus, fxBuses[slot].index]);
				NodeWatcher.register(fxNodes[slot], true);
				fxKill[slot] = this.killDelay(fxName, opts);
			});
			this.route;
		});
		this.report("fx " ++ (slot + 1) ++ " " ++ name ++ " " ++ opts.asSortedArray.flatten);
	}

	// each FX in use writes to the next one in use, the last to the run mixer; the synths (those
	// playing too) to the first
	route {
		var out = runBus.index;
		(numSlots - 1 .. 0).do({ arg i;
			fxNodes[i] !? { arg node; node.set(\out_bus, out); out = fxBuses[i].index };
		});
		synthOut = out;
		synthGroup.set(\out_bus, out);
	}

	free {
		synthGroup.free;
		fxGroups.do(_.free);
		mixGroup.free;
		(fxBuses ++ [runBus, mainBus, silentBus]).do(_.free);
		randBuf !? _.free;
		samples.do(_.free);
	}
}
