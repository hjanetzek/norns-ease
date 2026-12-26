--- grid_labels: names for what each grid key does, for a host that shows the grid (zynthian)
--
-- a norns script's grid is code: what a key does depends on the page, held keys, the focused
-- track... this mod asks the running script for a short name per key, after each grid refresh,
-- and writes them where a host reads them.
--
-- the names come from, in order:
--   1. the script: a global `grid_labels` table (see README.md)
--   2. an overlay: grid_labels/overlays/<script name>.lua, returning the same table
--
-- they go to $XDG_RUNTIME_DIR/noodles/<NORNS_INSTANCE>.labels (next to norns-ease's shared
-- memory), a text file (README.md), replaced atomically, at most 10 times a second and only when
-- something changed.

local mod = require 'core/mods'

local M = {}

local INSTANCE = tonumber(os.getenv("NORNS_INSTANCE") or "0") or 0
local DIR = os.getenv("NORNS_SHM_DIR")
  or ((os.getenv("XDG_RUNTIME_DIR") or "/tmp") .. "/noodles")
local FILE = DIR .. "/" .. INSTANCE .. ".labels"
local OVERLAYS = _path.code .. "grid_labels/overlays/"
local LABEL_MAX = 7 -- characters per key
local TITLE_MAX = 40

local provider = nil  -- {key = function(x, y, cols, rows), title = function()}
local source = nil    -- "script" or "overlay"
local pending = false
local last = nil      -- the text last written
local last_at = 0     -- when the labels were last looked at
local ticker = nil    -- a metro: what changed within the last 0.1 s goes out too
local INTERVAL = 0.1

local function clean(s, max)
  if s == nil then return "" end
  s = tostring(s):gsub("[\t\r\n]", " ")
  if #s > max then s = s:sub(1, max) end
  return s
end

-- the grid the script draws on: its first connected vport
local function grid_size()
  for i = 1, 4 do
    local vp = grid.vports[i]
    if vp.device then return vp.device.cols or 16, vp.device.rows or 8 end
  end
  return 16, 8
end

-- the labels as text: a header, then one line per row of tab-separated names
local function render()
  local cols, rows = grid_size()
  local out = {}
  out[#out + 1] = "grid_labels 1 " .. cols .. " " .. rows
  out[#out + 1] = "script\t" .. clean(norns.state.name, 64) .. "\t" .. source
  out[#out + 1] = "title\t" .. clean(provider.title and provider.title(cols, rows), TITLE_MAX)
  for y = 1, rows do
    local line = {}
    for x = 1, cols do
      line[x] = clean(provider.key(x, y, cols, rows), LABEL_MAX)
    end
    out[#out + 1] = table.concat(line, "\t")
  end
  return table.concat(out, "\n") .. "\n"
end

local function write(text)
  os.execute("mkdir -p '" .. DIR .. "'")
  local tmp = FILE .. ".tmp"
  local f = io.open(tmp, "w")
  if not f then return end
  f:write(text)
  f:close()
  os.rename(tmp, FILE)
end

local function update()
  if not provider then return end
  local ok, text = pcall(render)
  if not ok then
    print("grid_labels: " .. tostring(text) .. " (labels off for this script)")
    provider = nil
    os.remove(FILE)
    return
  end
  if text ~= last then
    write(text)
    last = text
  end
end

--- the labels as a table, for the REPL and tests: rows of names, and the title
function M.current()
  if not provider then return nil end
  local cols, rows = grid_size()
  local t = {title = provider.title and provider.title(cols, rows) or ""}
  for y = 1, rows do
    t[y] = {}
    for x = 1, cols do t[y][x] = provider.key(x, y, cols, rows) or "" end
  end
  return t
end

--- print the labels (REPL: grid_labels_mod.dump())
function M.dump()
  local t = M.current()
  if not t then print("grid_labels: none for " .. tostring(norns.state.name)) return end
  print("grid_labels: " .. tostring(t.title))
  for y = 1, #t do
    local row = {}
    for x = 1, #t[y] do row[x] = string.format("%-7s", t[y][x]) end
    print(string.format("%2d ", y) .. table.concat(row, "|"))
  end
end

local function find_provider()
  if type(grid_labels) == "table" and type(grid_labels.key) == "function" then
    return grid_labels, "script"
  end
  local name = norns.state.name
  if name and name ~= "" then
    local path = OVERLAYS .. name .. ".lua"
    if util.file_exists(path) then
      local chunk, err = loadfile(path)
      if chunk then
        local ok, t = pcall(chunk)
        if ok and type(t) == "table" and type(t.key) == "function" then return t, "overlay" end
        print("grid_labels: overlay " .. path .. ": " .. tostring(ok and "no key function" or t))
      else
        print("grid_labels: overlay " .. path .. ": " .. tostring(err))
      end
    end
  end
  return nil
end

-- once: every grid vport's refresh also marks the labels for an update (the vports outlive
-- scripts). at startup, or at the first script after the mod was loaded at run time
local wrapped = false
local function wrap_refresh()
  if wrapped then return end
  wrapped = true
  for i = 1, 4 do
    local vp = grid.vports[i]
    local refresh = vp.refresh
    vp.refresh = function(...)
      local r = refresh(...)
      -- at most every INTERVAL; a refresh between gets out with the metro
      local now = util.time()
      if provider and now - last_at >= INTERVAL then
        last_at = now
        pending = false
        update()
      else
        pending = true
      end
      return r
    end
  end
end

mod.hook.register("system_post_startup", "grid_labels", wrap_refresh)

mod.hook.register("script_post_init", "grid_labels", function()
  wrap_refresh()
  provider, source = find_provider()
  last = nil
  if not provider then return end
  print("grid_labels: from the " .. source .. " (" .. FILE .. ")")
  update()
  -- a metro, not a clock: scripts cancel clock ids they kept, and ids are reused
  ticker = metro.init(function()
    if pending and util.time() - last_at >= INTERVAL then
      last_at = util.time()
      pending = false
      update()
    end
  end, INTERVAL)
  if ticker then ticker:start() end
end)

mod.hook.register("script_post_cleanup", "grid_labels", function()
  if ticker then metro.free(ticker.id) end
  ticker = nil
  provider = nil
  last = nil
  os.remove(FILE)
end)

-- the REPL's handle
grid_labels_mod = M

return M
