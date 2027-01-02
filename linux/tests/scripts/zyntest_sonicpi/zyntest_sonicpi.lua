-- zyntest_sonicpi: a test script for the SonicPi engine (Sonic Pi's synths, FX and samples).
-- plays a short loop through every kind of command, in norns' log:
--   ZYNTEST_SONICPI_READY       init done (the engine loaded)
--   ZYNTEST_SONICPI bar <n>     each bar
--   ZYNTEST_SONICPI error <..>  a command that raised an error in Lua
-- the engine logs each trigger in sclang's log (verbose 1): "SonicPi[<norns>]: synth tb303 ..."

engine.name = "SonicPi"

local bar = 0

local function cmd(name, ...)
  local ok, err = pcall(engine[name], ...)
  if not ok then print("ZYNTEST_SONICPI error " .. name .. ": " .. tostring(err)) end
end

local function play_bar()
  bar = bar + 1
  print("ZYNTEST_SONICPI bar " .. bar)
  if bar == 2 then cmd("fx", 2, "echo", "phase 0.25 decay 2 mix 0.4") end
  if bar == 3 then cmd("fx_set", 1, "mix 0.2 slide 1") end
  if bar == 4 then cmd("fx", 2, "none", "") end
  if bar == 5 then cmd("fx", 3, "slicer", "phase 0.125") end
  if bar == 6 then cmd("fx", 3, "none", ""); cmd("fx_set", 1, "mix 0.5") end

  cmd("sample", "bd_haus", "amp 1.5")
  cmd("synth", "tb303", "note 40 cutoff 80 release 0.3")
  clock.sleep(0.25)
  cmd("sample", "drum_cymbal_closed", "")
  cmd("play", 60)
  clock.sleep(0.25)
  cmd("synth", "sc808_snare", "")
  cmd("play_opts", 64, "amp 0.6 duration 0.4 pitch 0.5")
  clock.sleep(0.25)
  cmd("synth", "prophet", "note 52 release 0.6 cutoff 90 note_slide 0.2")
  cmd("sample", "ambi_choir", "start 0.1 finish 0.3 amp 0.8")
  clock.sleep(0.25)
  cmd("note_on", 1, "saw", "note 48 amp 0.5 release 0.2")
  cmd("synth", "winwood_lead", "note 67 release 0.5 amp 0.5")
  clock.sleep(0.25)
  cmd("note_set", 1, "note 50 note_slide 0.1")
  cmd("sample", "loop_amen", "beat_stretch 1 amp 0.6 finish 0.25")
  clock.sleep(0.25)
  cmd("note_off", 1)
  cmd("synth", "piano", "note 72 sustain 0.2 release 0.5")
  clock.sleep(0.5)
end

function init()
  cmd("verbose", 1)
  cmd("synth_defaults", "amp 0.8")
  cmd("use_synth", "beep")
  cmd("fx", 1, "reverb", "room 0.8 mix 0.5")
  cmd("volume", 1)
  -- global: a test can stop the loop (clock.cancel(zt_loop)) and play its own commands
  zt_loop = clock.run(function()
    while true do play_bar() end
  end)
  print("ZYNTEST_SONICPI_READY")
end

function redraw()
  screen.clear()
  screen.level(15)
  screen.move(4, 12)
  screen.text("zyntest sonicpi")
  screen.move(4, 28)
  screen.text("bar " .. bar)
  screen.update()
end

function cleanup()
  cmd("stop")
end
