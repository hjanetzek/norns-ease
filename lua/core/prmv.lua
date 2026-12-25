--- the script's parameters with their ranges and values, published for a host's own controllers
-- (zynthian) in the shared memory's PRMV block (plugin/noodles_shm.h). the layout goes out after a
-- script's init, when parameters are added later and when they are cleared; each value as it
-- changes (whichever way: menus, params:set, OSC /param, MIDI mapping, a pset), as the
-- parameter classes' set, set_raw and delta are watched.

local ParamSet = require 'core/paramset'
local hook = require 'core/hook'

local prmv = {}
if not _norns.prmv_layout then return prmv end -- an older matron

local TYPES = {
  [ParamSet.tNUMBER] = "number", [ParamSet.tOPTION] = "option", [ParamSet.tCONTROL] = "control",
  [ParamSet.tFILE] = "file", [ParamSet.tTAPER] = "taper", [ParamSet.tTRIGGER] = "trigger",
  [ParamSet.tTEXT] = "text", [ParamSet.tBINARY] = "binary",
}
local MAX = 1024

local ready = false -- off while a script is being set up: its init adds the parameters
local script_from = math.huge -- params' first index of the script's own (before: norns' own)
local record_of = {} -- params' index -> record (0-)
local index_of = {}  -- record -> params' index

local function clean(s)
  return (tostring(s == nil and "" or s):gsub("[\t\r\n\31]", " "))
end

local function num(v)
  if type(v) ~= "number" then return "" end
  return string.format("%.10g", v)
end

-- min, max, default, step, options of one parameter
local function range(p)
  local t = p.t
  if t == ParamSet.tNUMBER then
    return p.min, p.max, p.default, 1, nil
  elseif t == ParamSet.tOPTION then
    return 1, p.count, p.default, 1, p.options
  elseif t == ParamSet.tCONTROL then
    local c = p.controlspec
    local step = (c.step and c.step > 0) and c.step or (c.quantum or 0) * (c.maxval - c.minval)
    if step ~= step or step == math.huge or step == -math.huge then step = nil end -- (an infinite range)
    return c.minval, c.maxval, c.default, step, nil
  elseif t == ParamSet.tTAPER then
    return p.min, p.max, p.default, nil, nil
  elseif t == ParamSet.tBINARY then
    return 0, 1, p.default, 1, nil
  elseif t == ParamSet.tTRIGGER then
    return 0, 1, 0, 1, nil
  end
  return nil, nil, nil, nil, nil
end

local function value_of(p)
  local v = p.t ~= ParamSet.tTRIGGER and p:get() or 0
  return type(v) == "number" and v or 0
end

--- one parameter's value (by params' index)
function prmv.value(index)
  local r = record_of[index]
  local p = params.params[index]
  if not r or not p then return end
  local ok, text = pcall(function() return p:string() end)
  _norns.prmv_value(r, value_of(p), ok and clean(text) or "")
end

--- all of them: the layout, then every value
function prmv.publish()
  local lines, group = {}, ""
  record_of, index_of = {}, {}
  for i, p in ipairs(params.params) do
    if p.t == ParamSet.tSEPARATOR or p.t == ParamSet.tGROUP then
      group = clean(p.name)
    elseif TYPES[p.t] and #index_of < MAX then
      local min, max, default, step, options = range(p)
      local labels = {}
      for k, o in ipairs(options or {}) do labels[k] = clean(o) end
      lines[#lines + 1] = table.concat({
        i, clean(p.id), clean(p.name), group, TYPES[p.t], num(min), num(max), num(default), num(step),
        table.concat(labels, "\31"), i >= script_from and "script" or "system",
      }, "\t")
      record_of[i] = #index_of
      index_of[#index_of + 1] = i
    end
  end
  _norns.prmv_layout(table.concat(lines, "\n"), #index_of)
  for _, i in ipairs(index_of) do prmv.value(i) end
end

-- every way a value changes ends in the parameter's own set, set_raw or delta
local function watch(class)
  for _, name in ipairs({"set", "set_raw", "delta"}) do
    local original = class[name]
    if original then
      class[name] = function(self, ...)
        local r1, r2 = original(self, ...)
        if ready and self.id then
          local i = params.lookup[self.id]
          if i and params.params[i] == self then prmv.value(i) end
        end
        return r1, r2
      end
    end
  end
end
for _, name in ipairs({"number", "option", "control", "taper", "binary", "trigger", "file", "text"}) do
  watch(require('core/params/' .. name))
end

local add = ParamSet.add
ParamSet.add = function(self, ...)
  local r = add(self, ...)
  if ready and self == params then prmv.publish() end -- (a script's init adds them all at once: after it)
  return r
end
for _, name in ipairs({"add_separator", "add_group"}) do
  local original = ParamSet[name]
  ParamSet[name] = function(self, ...)
    local r = original(self, ...)
    if ready and self == params then prmv.publish() end
    return r
  end
end

for _, name in ipairs({"read", "bang"}) do
  local original = ParamSet[name]
  ParamSet[name] = function(self, ...)
    local r1, r2 = original(self, ...)
    if ready and self == params then
      for _, i in ipairs(index_of) do prmv.value(i) end
    end
    return r1, r2
  end
end

local clear = ParamSet.clear
ParamSet.clear = function(self, ...)
  clear(self, ...)
  if self == params then ready = false end -- Script.clear adds norns' own again right after
end

-- a script cleared (also when none follows): norns' own parameters are back, and they are the list
local Script = require 'core/script'
local script_clear = Script.clear
Script.clear = function(...)
  local r = script_clear(...)
  script_from = math.huge
  ready = true
  prmv.publish()
  return r
end

hook.script_pre_init:register("prmv", function()
  ready = false
  script_from = params.count + 1 -- what the script's init adds from here on is its own
end)
hook.script_post_init:register("prmv", function()
  ready = true
  prmv.publish()
end)
-- with no script: what norns has of its own, once it has started
hook.system_post_startup:register("prmv", function()
  ready = true
  prmv.publish()
end)

return prmv
