// the Crone: it receives OSC from *matron* and manages its CroneEngine.
//
// Several norns can share it (zynthian's chains: linux/README.md "Several norns"): NORNS_INSTANCES
// (1 if unset) CroneInstances, each with its own matron, crone, audio context, engine and polls.
// Instance N listens on sclang's port + 10 * N (instance 0: sclang's own), answers matron on
// 8888 + 10 * N, talks to crone-N on 9999 + 10 * N, and has scsynth's inputs and outputs 2N+1
// and 2N+2. Crone.context, .engine, .remoteAddr, .croneAddr are instance 0's, as they always were.
Crone {
	classvar <>bootOnInit = true;
	// the audio server
	classvar <>server;
	// port for sending OSC to matron (instance 0's; N: + 10 * N)
	classvar <>txPort = 8888;
	// matron's OSC port for Lua (instance 0's; N: + 10 * N)
	classvar <>luaPort = 10111;
	// server port
	classvar <>serverPort = 57122;
	// boot completion flag
	classvar <complete = 0;

	classvar useRemoteServer = false;

	// the norns this Crone serves: CroneInstance 0 .. numInstances - 1
	classvar <instances;
	classvar <numInstances = 1;
	// the server's OSC functions (not an instance's)
	classvar <>oscfunc;

	*instance { arg n = 0; ^instances !? { instances[n] } }
	*context { ^this.instance(0) !? _.context }
	*engine { ^this.instance(0) !? _.engine }
	*remoteAddr { ^this.instance(0) !? _.remoteAddr }
	*croneAddr { ^this.instance(0) !? _.croneAddr }
	*setEngine { arg name; this.instance(0).setEngine(name) }

	*initClass {
		StartUp.add { // defer until after sclang init
			numInstances = ("NORNS_INSTANCES".getenv ? "1").asInteger.clip(1, 16);
			instances = Array.fill(numInstances, { arg i; CroneInstance.new(i) });

			"SC_JACK_DEFAULT_INPUTS".setenv("");
			"SC_JACK_DEFAULT_OUTPUTS".setenv("");

			if (Crone.bootOnInit) {
				Crone.startBoot;
			}
		}
	}

	*runShellCommand { arg str;
		var p,l;
		p = Pipe.new(str, "r");
		l = p.getLine;
		while({l.notNil}, {l.postln; l = p.getLine; });
		p.close;
	}

	*startBoot {
		if(useRemoteServer, {
			Server.default = Server.remote(\crone, NetAddr("127.0.0.1", serverPort));
			server = Server.default;
			server.doWhenBooted {
				Crone.finishBoot;
			};
		}, {
			Server.scsynth;
			server = Server.local;
			// a stereo pair in and out for each norns
			server.options.numInputBusChannels = 2 * numInstances;
			server.options.numOutputBusChannels = 2 * numInstances;
			// Windows (windows/run.ps1): the scsynth built with JACK, not the installed one
			if("NORNS_SCSYNTH".getenv.notNil, {
				Server.program = "NORNS_SCSYNTH".getenv;
				// and add-on units that lie in dust, as scripts bring them
				server.options.ugenPluginsPath = ["NORNS_SC_PLUGINS".getenv, "NORNS_DUST_PLUGINS".getenv].reject(_.isNil);
				// a soundcard buffer that 64 does not divide (96) needs smaller blocks, or
				// part of every buffer stays silent
				"NORNS_SC_BLOCK".getenv !? { |n| server.options.blockSize = n.asInteger };
			});
			serverPort = server.addr.port;
			server.options.memSize = 2**16; // 64 MB
			server.latency = 0.05;
			server.waitForBoot {
				Crone.finishBoot;
			};
		});

		postln("\n-------------------------------------------------");
		postln(" Norns startup");
		postln("");
		postln(" OSC rx port: " ++ NetAddr.langPort);
		postln(" OSC tx port: " ++ txPort);
		postln(" server port: " ++ serverPort);
		postln(" crone port: 9999");
		postln(" norns: " ++ numInstances ++ " (ports + 10 for each)");
		postln("--------------------------------------------------\n");
	}

	*finishBoot {
		var startupSoundOff = ("HOME".getenv ? "/home/we") +/+ "dust/data/system.startup-sound-off";

		CroneDefs.sendDefs(server);
		server.sync;
		// scsynth gone (a crash, killed): sclang goes too, so that whoever runs the server
		// (norns-run --server) sees it, instead of norns that answer and make no sound
		ServerQuit.add({ arg srv;
			if(srv == server, {
				postln("crone: scsynth exited: sclang quits");
				0.exit;
			});
		});
		// each norns its own port; then instance 0's audio context (boilerplate routing and
		// analysis) straight away, as ever. the others' when their matron first asks (/ready)
		instances.do({ arg inst; inst.listen });
		instances[0].start;
		this.initOscRx;

		complete = 1;

		// The Settings menu saves this preference before the audio server starts.
		// and NORNS_STARTUP_SOUND=0 (norns-run --server: norns as an engine)
		if(File.exists(startupSoundOff).not && ("NORNS_STARTUP_SOUND".getenv != "0"), {
			{ SinOsc.ar([218,223]) * 0.125 * EnvGen.ar(Env.linen(2, 3, 6), doneAction:2) }.play(server);
		});

	}

	*initOscRx {
		oscfunc = (
			// recompile the sclang library! (every norns' engine goes with it: instance 0 only)
			'/recompile':OSCFunc.new({
				postln("recompile...");
				thisProcess.recompile;
			}, '/recompile', recvPort: NetAddr.langPort),
		);
	}
}

// one norns of those the Crone serves
CroneInstance {
	var <index;
	// sclang's port for this norns' messages, matron's port for the answers, crone's
	var <port, <remoteAddr, <croneAddr;
	// its CroneAudioContext, CroneEngine and polls (CronePolls)
	var <context, <>engine, <polls;
	var <oscfunc;
	var starting = false, waiting;
	// the Condition of a free in progress (freeEngineNow)
	var freeing;

	*new { arg index; ^super.new.init(index) }

	init { arg argIndex;
		index = argIndex;
		port = NetAddr.langPort + (10 * index);
		remoteAddr = NetAddr("127.0.0.1", Crone.txPort + (10 * index));
		croneAddr = NetAddr("127.0.0.1", 9999 + (10 * index));
		polls = CronePolls.new(this);
		waiting = List.new;
	}

	// a JACK client of this norns: "crone-N"
	jackName { arg base; ^base ++ "-" ++ index }

	// sclang's own port is instance 0's; the others open theirs
	listen {
		if(index > 0, {
			if(thisProcess.openUDPPort(port).not, {
				postln("crone: norns " ++ index ++ ": could not open port " ++ port);
			});
		});
		this.initOscRx;
	}

	// its audio context (once), wired to its crone; then done
	start { arg done;
		if(context.notNil, { done.value; ^this });
		done !? { waiting.add(done) };
		if(starting, { ^this });
		starting = true;
		fork {
			var crone = this.jackName("crone"), first = 2 * index + 1;
			Crone.runShellCommand("jack_connect \"" ++ crone ++ ":output_5\" \"SuperCollider:in_" ++ first ++ "\"");
			Crone.runShellCommand("jack_connect \"" ++ crone ++ ":output_6\" \"SuperCollider:in_" ++ (first + 1) ++ "\"");
			Crone.runShellCommand("jack_connect \"SuperCollider:out_" ++ first ++ "\" \"" ++ crone ++ ":input_5\"");
			Crone.runShellCommand("jack_connect \"SuperCollider:out_" ++ (first + 1) ++ "\" \"" ++ crone ++ ":input_6\"");
			context = CroneAudioContext.new(Crone.server, this);
			Crone.server.sync;
			starting = false;
			waiting.do(_.value);
			waiting.clear;
		}
	}

	setEngine { arg name;
		var class;
		class = CroneEngine.allSubclasses.detect({ arg n; n.asString == name.asString });
		if(class.notNil, {
			fork {
				this.freeEngineNow;
				class.new(context, {
					arg theEngine;
					postln("-----------------------");
					postln("-- crone: done loading engine, starting reports (norns " ++ index ++ ")");
					postln("--------");

					this.engine = theEngine;
					postln("engine: " ++ this.engine);

					this.reportCommands;
					this.reportPolls;
				});
			}
		}, {
		   postln("warning: didn't find engine: " ++ name.asString);
		   this.reportCommands;
		   this.reportPolls;
		});
	}

	// the engine's alloc threw: its synths go, Lua hears why (the script stops with an error)
	engineFailed { arg theEngine, error;
		var name = theEngine.class.name.asString.replace("Engine_", "");
		postln("### engine " ++ name ++ " failed to load (norns " ++ index ++ "): " ++ error.errorString);
		context.xg.freeAll;
		NetAddr("127.0.0.1", Crone.luaPort + (10 * index)).sendMsg('/engine/error', name, error.errorString);
	}

	// in a routine. the engine is taken out first: a second caller (a script's cleanup sends
	// /engine/free, and the next script's /engine/load/name follows at once) waits for this free
	// instead of freeing the same engine again
	freeEngineNow {
		var old = engine, cond;
		if(old.notNil, {
			engine = nil;
			cond = freeing = Condition.new(false);
			postln("free engine: " ++ old ++ " (norns " ++ index ++ ")");
			old.deinit({ cond.test = true; cond.signal; });
			cond.wait;
			if(freeing === cond, { freeing = nil });
		}, {
			freeing !? { arg c; c.wait };
		});
	}

	freeEngine { fork { this.freeEngineNow } }

	// its norns ended (matron's /engine/kill, also sent by norns-run --instance when its norns
	// goes, crashed or not): the engine, the polls and the audio context go; a norns that starts
	// on this slot gets new ones (/ready)
	stop {
		// (not while its context is being made: that norns is starting, not ending)
		if(starting.not, {
			fork {
				this.freeEngineNow;
				polls.clear;
				if(context.notNil, {
					postln("crone: norns " ++ index ++ " ended, its audio context goes");
					context.free;
					context = nil;
				});
			}
		});
	}

	// start a thread to continuously send a named report with a given interval
	startPoll { arg idx;
		var poll = polls.getPollFromIndex(idx);
		if(poll.notNil, {
			poll.start;
		}, {
			postln("startPoll failed; couldn't find index " ++ idx);
		});
	}

	stopPoll { arg idx;
		var poll = polls.getPollFromIndex(idx);
		if(poll.notNil, {
			poll.stop;
		}, {
			postln("stopPoll failed; couldn't find index " ++ idx);
		});
	}

	setPollTime { arg idx, dt;
		var pt = polls.getPollFromIndex(idx);
		if(pt.notNil, {
			pt.setTime(dt);
		}, {
			postln("setPollTime failed; couldn't find index " ++ idx);
		});
	}

	requestPollValue { arg idx;
		var poll = polls.getPollFromIndex(idx);
		if(poll.notNil, {
			poll.requestValue;
		});
	}

	reportEngines {
		var names = CroneEngine.allSubclasses.select {
			|class| class.name.asString.beginsWith("Engine_");
		}.collect({ arg n;
			n.asString.split($_).drop(1).join($_)
		});
		postln('engines: ' ++ names);
		remoteAddr.sendMsg('/report/engines/start', names.size);
		names.do({ arg name, i;
			remoteAddr.sendMsg('/report/engines/entry', i, name);

		});
		remoteAddr.sendMsg('/report/engines/end');
	}

	reportCommands {
		var commands = engine !? _.commands;
		remoteAddr.sendMsg('/report/commands/start', commands.size);
		commands.do({ arg cmd, i;
			postln('command entry: ' ++ [i, cmd.name, cmd.format]);
			remoteAddr.sendMsg('/report/commands/entry', i, cmd.name, cmd.format);
		});
		remoteAddr.sendMsg('/report/commands/end');
	}

	reportPolls {
		var num = polls.getNumPolls;
		remoteAddr.sendMsg('/report/polls/start', num);
		num.do({ arg i;
			var poll = polls.getPollFromIndex(i);
			postln(poll.name);
			// FIXME: polls should just have format system like commands?
			remoteAddr.sendMsg('/report/polls/entry', i, poll.name, if(poll.type == \value, {0}, {1}));
		});

		remoteAddr.sendMsg('/report/polls/end');
	}

	initOscRx {
		oscfunc = (

			// @module crone
			// @alias crone

				/// send a `/crone/ready` response if Crone is done starting up,
				/// otherwise send nothing
				// @function /ready
				'/ready':OSCFunc.new({
					arg msg, time, addr, recvPort;
					if(Crone.complete == 1) {
						this.start({
							postln(">>> /crone/ready " ++ index);
							remoteAddr.sendMsg('/crone/ready');
						});
					}
				}, '/ready', recvPort: port),

				// @section report management

				/// begin OSC engine report sequence
				// @function /report/engines
				'/report/engines':OSCFunc.new({
					arg msg, time, addr, recvPort;
					this.reportEngines;
				}, '/report/engines', recvPort: port),

				/// begin OSC command report sequence
				// @function /report/commands
				'/report/commands':OSCFunc.new({
					arg msg, time, addr, recvPort;
					this.reportCommands;
				}, '/report/commands', recvPort: port),

				/// begin OSC poll report sequence
				// @function /report/polls
				'/report/polls':OSCFunc.new({
					arg msg, time, addr, recvPort;
					this.reportPolls;
				}, '/report/polls', recvPort: port),

				// @function /engine/free
				// @function /engine/kill
				// its norns ends: engine, polls and audio context go
				'/engine/kill':OSCFunc.new({
					this.stop;
				}, '/engine/kill', recvPort: port),

				'/engine/free':OSCFunc.new({
					this.freeEngine;
				}, '/engine/free', recvPort: port),

				// @function /engine/load/name
				// @param engine name (string)
				'/engine/load/name':OSCFunc.new({
					arg msg, time, addr, recvPort;
					this.setEngine('Engine_' ++ msg[1]);
				}, '/engine/load/name', recvPort: port),

				// @function /poll/start
				// @param poll index (integer)
				'/poll/start':OSCFunc.new({
					arg msg, time, addr, recvPort;
					this.startPoll(msg[1]);
				}, '/poll/start', recvPort: port),

				// @function /poll/stop
				// @param poll index (integer)
				'/poll/stop':OSCFunc.new({
					arg msg, time, addr, recvPort;
					this.stopPoll(msg[1]);
				}, '/poll/stop', recvPort: port),

				/// set the period of a poll
				// @function /poll/time
				// @param poll index (integer)
				// @param poll period(float)
				'/poll/time':OSCFunc.new({
					arg msg, time, addr, recvPort;
					this.setPollTime(msg[1], msg[2]);
				}, '/poll/time', recvPort: port),


				/// set the period of a poll
				// @function /poll/request/value
				// @param poll index (integer)
				'/poll/request/value':OSCFunc.new({
					arg msg, time, addr, recvPort;
					this.requestPollValue(msg[1]);
				}, '/poll/request/value', recvPort: port),


				// @section AudioContext control

				// @function /audio/input/level
				// @param level in db (float: -inf..)
				'/audio/input/level':OSCFunc.new({
					arg msg, time, addr, recvPort;
					context.inputLevel(msg[1]);
				}, '/audio/input/level', recvPort: port),

				// @function /audio/output/level
				// @param level in db (float: -inf..)
				'/audio/output/level':OSCFunc.new({
					arg msg, time, addr, recvPort;
					context.outputLevel(msg[1]);
				}, '/audio/output/level', recvPort: port),

				// @function /audio/monitor/level
				// @param level (float: [0, 1])
				'/audio/monitor/level':OSCFunc.new({
					arg msg, time, addr, recvPort;
					context.monitorLevel(msg[1]);
				}, '/audio/monitor/level', recvPort: port),

				// @function /audio/monitor/mono
				'/audio/monitor/mono':OSCFunc.new({
					arg msg, time, addr, recvPort;
					context.monitorMono;
				}, '/audio/monitor/mono', recvPort: port),

				// @function /audio/monitor/stereo
				'/audio/monitor/stereo':OSCFunc.new({
					arg msg, time, addr, recvPort;
					context.monitorStereo;
				}, '/audio/monitor/stereo', recvPort: port),

				// toggle monitoring altogether (will cause clicks)
				// @function /audio/monitor/on
				'/audio/monitor/on':OSCFunc.new({
					arg msg, time, addr, recvPort;
					context.monitorOn;
				}, '/audio/monitor/on', recvPort: port),

				// @function /audio/monitor/off
				'/audio/monitor/off':OSCFunc.new({
					arg msg, time, addr, recvPort;
					context.monitorOff;
				}, '/audio/monitor/off', recvPort: port),

				// toggle pitch analysis (save CPU)
				// @function /audio/pitch/on
				'/audio/pitch/on':OSCFunc.new({
					arg msg, time, addr, recvPort;
					context.pitchOn;
				}, '/audio/pitch/on', recvPort: port),

				// @function /audio/pitch/off
				'/audio/pitch/off':OSCFunc.new({
					arg msg, time, addr, recvPort;
					context.pitchOff;
				}, '/audio/pitch/off', recvPort: port),

		);
	}
}
