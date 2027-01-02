-- zyntest_nb: a test script for nb voices (the nb_sonicpi mod: NORNS_MODS=nb_sonicpi).
-- plays a short phrase on an nb voice in a loop: ZYNTEST_NB_VOICE (default "sonicpi 1", the
-- nb_sonicpi mod's; its FX on from bar 2). ZYNTEST_NB_PARAMS "id=value;id=value": params set
-- before the first bar (e.g. a sample to load). nb itself is not in the repository: copy it
-- (github.com/sixolet/nb) to lib/nb of this folder.
-- in norns' log:
--   ZYNTEST_NB_READY            init done
--   ZYNTEST_NB bar <n> <voice>  each bar, and the voice's name (none: the mod isn't loaded)
--   ZYNTEST_NB error <..>       a call that raised an error in Lua

local nb = include("zyntest_nb/lib/nb/lib/nb")

local VOICE = os.getenv("ZYNTEST_NB_VOICE") or "sonicpi 1"
local PARAMS = os.getenv("ZYNTEST_NB_PARAMS") or ""
local bar = 0

local function try(f, ...)
  local ok, err = pcall(f, ...)
  if not ok then print("ZYNTEST_NB error " .. tostring(err)) end
end

local function play_bar()
  bar = bar + 1
  local player = params:lookup_param("voice"):get_player()
  print("ZYNTEST_NB bar " .. bar .. " " .. (player.name or "none"))
  if bar == 2 and params.lookup["nb_sonicpi_fx"] then
    try(params.set, params, "nb_sonicpi_fx", 2) -- reverb
  end
  for _, note in ipairs({ 48, 55, 60, 63 }) do
    try(player.play_note, player, note, 0.8, 0.2)
    clock.sleep(0.25)
  end
end

function init()
  nb.voice_count = 1
  nb:init()
  nb:add_param("voice", "voice")
  nb:add_player_params()
  params:set("voice_hidden_string", VOICE)
  zt_loop = clock.run(function()
    clock.sleep(1.2) -- nb picks the player a second after add_param
    for id, v in PARAMS:gmatch("([^=;]+)=([^;]*)") do
      try(params.set, params, id, tonumber(v) or v)
    end
    if PARAMS ~= "" then clock.sleep(1) end
    while true do play_bar() end
  end)
  print("ZYNTEST_NB_READY")
end

function redraw()
  screen.clear()
  screen.level(15)
  screen.move(4, 12)
  screen.text("zyntest nb")
  screen.move(4, 28)
  screen.text("bar " .. bar)
  screen.update()
end

function cleanup()
  try(function() params:lookup_param("voice"):get_player():stop_all() end)
end
