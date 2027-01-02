--- what a host (zynthian) needs to know to load a script into norns, in the shared memory
-- (plugin/noodles_shm.h): whether norns has finished starting (header.ready, published by
-- core/startup.lua) and which script runs (the SCRIPT block): loading until its init has run,
-- running, or failed.

local shm_state = {}
if not _norns.publish_script then return shm_state end -- an older matron

local NONE, LOADING, RUNNING, ERROR = 0, 1, 2, 3
local state = NONE

local function publish(s, path)
  state = s
  path = path or ""
  local real = path ~= "" and _norns.to_real and _norns.to_real(path) or path
  _norns.publish_script(s, path, real)
end

local Script = require 'core/script'
local hook = require 'core/hook'

local clear = Script.clear
Script.clear = function(...)
  local r = clear(...)
  publish(NONE)
  return r
end

local load = Script.load
Script.load = function(filename, ...)
  local r = load(filename, ...)
  -- it never got as far as running (not found, or an error in the file): say so
  if state == NONE and filename ~= nil then publish(ERROR, norns.state.script ~= "" and norns.state.script or filename) end
  return r
end

-- the engine loads now; init runs once it has
hook.script_pre_init:register("shm_state", function() publish(LOADING, norns.state.script) end)

local init_done = norns.init_done
norns.init_done = function(status, ...)
  -- the menu's part can fail in the script's redraw (bline's splash calls clock.sleep outside a
  -- coroutine): the state follows init's status all the same, and the error goes on as before
  local ok, r = pcall(init_done, status, ...)
  publish(status == true and RUNNING or ERROR, norns.state.script)
  if not ok then error(r, 0) end
  return r
end

local scripterror = norns.scripterror
norns.scripterror = function(msg, ...)
  local r = scripterror(msg, ...)
  if state == LOADING then publish(ERROR, norns.state.script) end -- a missing engine, say
  return r
end

return shm_state
