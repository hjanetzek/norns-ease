-- zyntest_grid: a test script for zynthian's scenarios (norns as an engine). no engine, quick to
-- load, everything it does in the log:
--
-- grid keys (the virtual grid: the surface or "grid in") light the key and send a note on/off on
-- the "record" device (found by name in midi.devices): note = (x-1) + 16 * (y-1), channel 1.
--   log: ZYNTEST grid <x> <y> <z> -> <note>
-- MIDI on port 1 ("virtual in": the chain's MIDI, zynseq's playback) lights the key of the note
-- and counts.  log: ZYNTEST in <note> <vel> (<count>)
-- two parameters for PRMV / pset / snapshot checks: zt_number (0-100, 42), zt_option (a b c, b).
-- ready: ZYNTEST_GRID_READY

local g = grid.connect()
local m = midi.connect(1)
local lit = {}
local count = 0

local function record_device()
  for _, d in pairs(midi.devices) do
    if d.name == "record" then return d end
  end
  return nil
end

local function key_of(note)
  return note % 16 + 1, math.floor(note / 16) % 8 + 1
end

local function redraw_grid()
  g:all(0)
  for k, v in pairs(lit) do
    if v then
      local x, y = k:match("(%d+),(%d+)")
      g:led(tonumber(x), tonumber(y), 15)
    end
  end
  g:refresh()
end

function redraw()
  screen.clear()
  screen.level(15)
  screen.move(4, 12)
  screen.text("zyntest grid")
  screen.move(4, 28)
  screen.text("midi in: " .. count)
  screen.move(4, 44)
  screen.text("record: " .. (record_device() and "yes" or "none"))
  screen.update()
end

function init()
  params:add_number("zt_number", "number", 0, 100, 42)
  params:add_option("zt_option", "option", {"a", "b", "c"}, 2)

  g.key = function(x, y, z)
    local note = (x - 1) + 16 * (y - 1)
    lit[x .. "," .. y] = z == 1
    local rec = record_device()
    if rec then
      if z == 1 then rec:note_on(note, 100, 1) else rec:note_off(note, 0, 1) end
    end
    print(string.format("ZYNTEST grid %d %d %d -> %d%s", x, y, z, note, rec and "" or " (no record device)"))
    redraw_grid()
  end

  m.event = function(data)
    local msg = midi.to_msg(data)
    if msg.type == "note_on" or msg.type == "note_off" then
      local on = msg.type == "note_on" and msg.vel > 0
      if on then count = count + 1 end
      local x, y = key_of(msg.note)
      lit[x .. "," .. y] = on
      print(string.format("ZYNTEST in %d %d (%d)", msg.note, on and msg.vel or 0, count))
      redraw_grid()
      redraw()
    end
  end

  redraw_grid()
  redraw()
  print("ZYNTEST_GRID_READY vport1=" .. tostring(midi.vports[1].name) .. " vport2=" .. tostring(midi.vports[2].name))
end
