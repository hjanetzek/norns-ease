--- nb_sonicpi: Sonic Pi's synths as nb voices ("sonicpi 1" .. "sonicpi 4")
--
-- each voice plays one of Sonic Pi's gated synths (held notes: note_on .. note_off), with its own
-- amp, pan, filter and envelope; the voices of a norns share one FX slot (reverb, echo, ...). the
-- sound is made by lib/nb_sonicpi.sc (SonicPiPlayer, as Engine_SonicPi's), in this norns' audio
-- context and outputs, whatever engine the script runs. needs the package norns-sonicpi-assets.

local mod = require 'core/mods'

local NUM_VOICES = 4

-- this norns' sclang port: norns-ease runs several norns on one server, norns N on 57120 + 10 * N
local INSTANCE = tonumber(os.getenv("NORNS_INSTANCE") or "0") or 0
local DEST = { "localhost", 57120 + 10 * INSTANCE }

-- the gated synths (synthdefs/gated) and the filter controls each has, with their defaults
-- (cutoff in MIDI notes, res 0..1); nil: the synth has none, its param is hidden
local SYNTHS = {
  { "beep" }, { "saw", 100 }, { "square", 100 }, { "tri", 100 }, { "pulse", 100 },
  { "subpulse", 100 }, { "dsaw", 100 }, { "dpulse", 100 }, { "dtri", 100 }, { "fm", 100 },
  { "mod_saw", 100 }, { "mod_dsaw", 100 }, { "mod_sine", 100 }, { "mod_tri", 100 },
  { "mod_pulse", 100 }, { "mod_fm", 100 }, { "supersaw", 130, 0.7 }, { "tech_saws", 130, 0.7 },
  { "prophet", 110, 0.7 }, { "tb303", 120, 0.9 }, { "zawa", 100, 0.9 }, { "hoover", 130, 0.1 },
  { "growl", 130, 0.7 }, { "hollow", 90, 0.99 }, { "dark_ambience", 110, 0.7 },
  { "winwood_lead", 119, 0.2 }, { "blade", 100 }, { "rodeo", 95 }, { "bass_foundation", 83, 0.5 },
  { "bass_highend", 102, 0.9 }, { "chiplead" }, { "chipbass" }, { "chipnoise" }, { "pluck" },
  { "piano" }, { "rhodey" }, { "kalimba" }, { "organ_tonewheel" }, { "gabberkick", 119, 0.2 },
  { "noise", 110, 0 }, { "bnoise", 110, 0 }, { "pnoise", 110, 0 }, { "gnoise", 110, 0 },
  { "cnoise", 110, 0 },
}
local SYNTH_NAMES = {}
for i, s in ipairs(SYNTHS) do SYNTH_NAMES[i] = s[1] end

-- the shared FX: Sonic Pi's FX name and the opts it starts with (mix: its own param)
local FX = {
  { "none", "" }, { "reverb", "room 0.7" }, { "echo", "phase 0.375 decay 4" },
  { "distortion", "distort 0.6" }, { "lpf", "cutoff 80" }, { "tremolo", "phase 0.25" },
  { "slicer", "phase 0.25" }, { "bitcrusher", "bits 6" }, { "krush", "" }, { "ixi_techno", "phase 4" },
}
local FX_NAMES = {}
for i, f in ipairs(FX) do FX_NAMES[i] = f[1] end

local function send(cmd, args)
  osc.send(DEST, "/nb_sonicpi/" .. cmd, args or {})
end

-- "key value ..." for the opts SonicPiPlayer parses
local function opts(t)
  local s = {}
  for k, v in pairs(t) do s[#s + 1] = k .. " " .. string.format("%.6g", v) end
  return table.concat(s, " ")
end

local next_id = 0       -- note ids, one sequence for every voice of this norns
local active_voices = 0 -- voices in use (the FX group is shown while there are any)
local fx_running = "none"

local function pid(i, name) return "nb_sonicpi_" .. i .. "_" .. name end

local function set_fx()
  local name = FX_NAMES[params:get("nb_sonicpi_fx")]
  fx_running = name
  local o = name == "none" and "" or (FX[params:get("nb_sonicpi_fx")][2] .. " mix " .. params:get("nb_sonicpi_fx_mix"))
  send("fx", { 1, name, o })
end

local function add_fx_params()
  if params.lookup["nb_sonicpi_fx_group"] then return end
  params:add_group("nb_sonicpi_fx_group", "sonicpi fx", 2)
  params:add_option("nb_sonicpi_fx", "fx", FX_NAMES, 1)
  params:set_action("nb_sonicpi_fx", set_fx)
  params:add_control("nb_sonicpi_fx_mix", "mix", controlspec.new(0, 1, "lin", 0.01, 0.4))
  params:set_action("nb_sonicpi_fx_mix", function(v)
    if fx_running ~= "none" then send("fx_set", { 1, "mix " .. v }) end
  end)
  params:hide("nb_sonicpi_fx_group")
end

local function add_player(i)
  local player = {
    held = {},  -- note -> { id =, vel = }
    bend = 0,
    mod = 0,
    slew = 0,
  }

  local function get(name) return params:get(pid(i, name)) end
  local function synth() return SYNTHS[get("synth")] end

  -- the opts of a note: this voice's params (the filter where the synth has one), vel on amp
  local function note_opts(note, vel)
    local s = synth()
    local o = {
      note = note + player.bend, amp = get("amp") * vel, pan = get("pan"),
      attack = get("attack"), decay = get("decay"), sustain_level = get("sustain_level"),
      release = get("release"),
    }
    if s[2] then o.cutoff = util.clamp(get("cutoff") + player.mod * 40, 0, 130) end
    if s[3] then o.res = get("res") end
    if player.slew > 0 then o.slide = player.slew end
    return o
  end

  -- opts to every held note of this voice
  local function set_held(o)
    local s = opts(o)
    for _, h in pairs(player.held) do send("note_set", { h.id, s }) end
  end

  local function show_filter()
    local s = synth()
    if s[2] then params:show(pid(i, "cutoff")) else params:hide(pid(i, "cutoff")) end
    if s[3] then params:show(pid(i, "res")) else params:hide(pid(i, "res")) end
  end

  function player:describe()
    return {
      name = "sonicpi " .. i,
      supports_bend = true,
      supports_slew = true,
      modulate_description = "cutoff",
      note_mod_targets = {},
      params = { pid(i, "synth"), pid(i, "amp"), pid(i, "pan"), pid(i, "cutoff"), pid(i, "res"),
        pid(i, "attack"), pid(i, "decay"), pid(i, "sustain_level"), pid(i, "release") },
    }
  end

  function player:add_params()
    add_fx_params()
    params:add_group(pid(i, "group"), "sonicpi " .. i, 9)
    params:add_option(pid(i, "synth"), "synth", SYNTH_NAMES, tab.key(SYNTH_NAMES, "prophet"))
    params:set_action(pid(i, "synth"), function()
      -- the synth's own filter defaults (a pset sets its saved ones after this)
      local s = synth()
      if s[2] then params:set(pid(i, "cutoff"), s[2], true) end
      if s[3] then params:set(pid(i, "res"), s[3], true) end
      show_filter()
      _menu.rebuild_params()
    end)
    params:add_control(pid(i, "amp"), "amp", controlspec.new(0, 2, "lin", 0.01, 1))
    params:add_control(pid(i, "pan"), "pan", controlspec.new(-1, 1, "lin", 0.01, 0))
    params:set_action(pid(i, "pan"), function(v) set_held({ pan = v }) end)
    params:add_control(pid(i, "cutoff"), "cutoff", controlspec.new(0, 130, "lin", 0.5, 110))
    params:set_action(pid(i, "cutoff"), function(v)
      if synth()[2] then set_held({ cutoff = util.clamp(v + player.mod * 40, 0, 130) }) end
    end)
    params:add_control(pid(i, "res"), "res", controlspec.new(0, 0.99, "lin", 0.01, 0.7))
    params:set_action(pid(i, "res"), function(v) if synth()[3] then set_held({ res = v }) end end)
    params:add_control(pid(i, "attack"), "attack", controlspec.new(0, 10, "lin", 0.01, 0.01, "s"))
    params:add_control(pid(i, "decay"), "decay", controlspec.new(0, 10, "lin", 0.01, 0, "s"))
    params:add_control(pid(i, "sustain_level"), "sustain level", controlspec.new(0, 1, "lin", 0.01, 1))
    params:set_action(pid(i, "sustain_level"), function(v) set_held({ sustain_level = v }) end)
    params:add_control(pid(i, "release"), "release", controlspec.new(0.01, 10, "exp", 0.01, 0.5, "s"))
    params:hide(pid(i, "group"))
  end

  function player:note_on(note, vel)
    local old = self.held[note]
    if old then send("note_off", { old.id }) end
    next_id = next_id + 1
    self.held[note] = { id = next_id, vel = vel }
    send("note_on", { next_id, synth()[1], opts(note_opts(note, vel)) })
  end

  function player:note_off(note)
    local h = self.held[note]
    if h then
      send("note_off", { h.id })
      self.held[note] = nil
    end
  end

  function player:pitch_bend(note, amount)
    self.bend = amount
    for n, h in pairs(self.held) do
      send("note_set", { h.id, "note " .. string.format("%.6g", n + amount) })
    end
  end

  function player:modulate(val)
    self.mod = val
    if synth()[2] then set_held({ cutoff = util.clamp(get("cutoff") + val * 40, 0, 130) }) end
  end

  function player:set_slew(s) self.slew = s end

  function player:modulate_note(note, key, value) end

  function player:stop_all()
    for note in pairs(self.held) do self:note_off(note) end
  end

  function player:active()
    if self.is_active then return end
    self.is_active = true
    active_voices = active_voices + 1
    send("init") -- this norns' player, before the first note needs it
    params:show(pid(i, "group"))
    params:show("nb_sonicpi_fx_group")
    show_filter()
    _menu.rebuild_params()
  end

  function player:inactive()
    if not self.is_active then return end
    self.is_active = false
    active_voices = active_voices - 1
    self:stop_all()
    params:hide(pid(i, "group"))
    if active_voices == 0 then params:hide("nb_sonicpi_fx_group") end
    _menu.rebuild_params()
  end

  note_players = note_players or {}
  note_players["sonicpi " .. i] = player
end

mod.hook.register("script_pre_init", "nb_sonicpi pre init", function()
  next_id, active_voices, fx_running = 0, 0, "none"
  for i = 1, NUM_VOICES do add_player(i) end
end)

-- the script's sounds end with it (a script that uses the voices next gets a new player)
mod.hook.register("script_post_cleanup", "nb_sonicpi post cleanup", function()
  send("free")
end)
