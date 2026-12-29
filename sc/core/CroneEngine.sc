// an audio "engine."
// maintains some DSP processing and provides control over parameters and analysis results
// new engines should inherit from this
CroneEngine {
	// an AudioContext
	var <context;

	// list of registered commands
	var <commands;
	var <commandNames;

	// list of registered polls
	var <pollNames;

	*new { arg context, doneCallback;
		^super.new.init(context, doneCallback);
	}

	init { arg argContext, doneCallback;
		commands = List.new;
		commandNames = Dictionary.new;
		pollNames = Set.new;
		context = argContext;
		context.postln;
		fork {
			var failed = nil;
			// an error in alloc (a SynthDef that doesn't build, say) would end this routine without
			// the callback, and the script would wait for its engine forever: say so instead
			try { this.alloc } { arg error; failed = error };
			if(failed.notNil, {
				context.instance.engineFailed(this, failed);
			}, {
				// what alloc sent (SynthDefs, buffers) is on the server before the script plays
				Crone.server.sync;
				doneCallback.value(this);
			});
		};
	}

	alloc {
		// subclass responsibility to allocate server resources, this method is called in a Routine so it's okay to s.sync
	}

	addPoll { arg name, func, periodic=true;
		name = name.asSymbol;
		context.instance.polls.register(name, func, periodic:periodic);
		pollNames.add(name);
		^context.instance.polls.getPollFromName(name);
	}

	// deinit is called in a routine
	deinit { arg doneCallback;
		postln("CroneEngine.free");
		commands.do({ arg com;
			com.oscdef.free;
		});
		pollNames.do({ arg name;
			context.instance.polls.remove(name);
		});
		// subclass responsibility to implement free
		this.free;
		Crone.server.sync;
		doneCallback.value(this);
	}


	addCommand { arg name, format, func;
		var idx, cmd;
		name = name.asSymbol;
		postln([ "CroneEngine adding command", name, format, func ]);
		if(commandNames[name].isNil, {
			idx = commandNames.size;
			commandNames[name] = idx;
			cmd = Event.new;
			cmd.name = name;
			cmd.format = format;
			// its norns' only (CroneInstance): several engines can have the same commands
			cmd.oscdef = OSCdef(if(context.instance.index == 0, { name }, { (name ++ "_" ++ context.instance.index).asSymbol }), {
				arg msg, time, addr, rxport;
				// ["CroneEngine rx command", msg, time, addr, rxport].postln;
				func.value(msg);
			}, ("/command/"++name).asSymbol, recvPort: context.instance.port);
			commands.add(cmd);
		}, {
			idx = commandNames[name];
		});
		^idx
	}

}


// dummy engine
Engine_None : CroneEngine {
	*new { arg context, doneCallback;
		^super.new(context, doneCallback);
	}

	alloc {}

	free {}
}
