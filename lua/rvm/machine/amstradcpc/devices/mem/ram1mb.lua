-- 1MB RAM expansion for Retro Virtual Machine 2.x, Amstrad CPC 464/664/6128.
--
-- RVM loads this file because a machine (.rvm) lists it as a device:
--   devices : {
--     { class : 'rvm.machine.amstradcpc.devices.mem.ram1mb',
--       size : 1024,          -- optional: 128, 256, 512, 1024, 2048 or 4096 (K), default 1024
--       internal : false }    -- optional, CPC 6128: bank 0 is the 6128's own second 64K
--   }
-- Banks are selected the dk'tronics way (OUT &7Fxx,&C0..&FF), and the second 512K through
-- &7Exx, as on the Yarek/RAM7 expansions; at 2MB and 4MB the rest through &7Dxx..&78xx, as on
-- the 4MB expansions. It works next to the M4 Board. It takes the same
-- slot as RVM's X-Mem, which has its own RAM, so a machine has one or the other.
-- The emulation is native: ram1mb/ram1mb.dll (Windows) or ram1mb/ram1mb.so (Linux).

local ffi = require 'ffi'
local h = require 'h'
local data = require 'h.data'
local device = require 'rvm.device'

local CLASS = 'rvm.machine.amstradcpc.devices.mem.ram1mb'
local NAME = '1MB RAM Expansion'

local WIN = ffi.os == 'Windows'
local SEP = WIN and '\\' or '/'
local here = debug.getinfo(1, 'S').source:gsub('^@', ''):match('^(.*[/\\])') or ('.' .. SEP)
local base = here .. 'ram1mb' .. SEP

ffi.cdef [[
  typedef struct { int z80, bankW, ram, bank, ramD, bankD, gate, pal, reset, mapper, outF, tag; } rvmR1Offsets;
  void* r1Create(int sizeK, int internal);
  int r1Attach(void* ctx, void* machine, const rvmR1Offsets* o);
  int r1Size(void* ctx);
  int r1SetSize(void* ctx, int sizeK);
  void r1SetInternal(void* ctx, int on);
  unsigned char* r1Mem(void* ctx);
  unsigned int r1GetConfig(void* ctx);
  void r1SetConfig(void* ctx, unsigned int v);
]]

local lib = ffi.load(base .. (WIN and 'ram1mb.dll' or 'ram1mb.so'))

-- Struct offsets. The CPC 464/664/6128 machine structs share the same layout up to these
-- fields, so ask LuaJIT for them; fall back to values read from RVM 2.x if a type is missing.
local function off(ct, field, fallback)
  local ok, v = pcall(ffi.offsetof, ct, field)
  return (ok and v) or fallback
end
local function offsets(is6128)
  return ffi.new('rvmR1Offsets', {
    z80 = off('amstradCPC464', 'z80', 0x98),
    bankW = off('amstradCPC464', 'bankW', 0xD0),
    ram = off('amstradCPC464', 'ram', 0xD8),
    bank = off('amstradCPC464', 'bank', 0xE8),
    ramD = off('amstradCPC464', 'ramD', 0x108),
    bankD = off('amstradCPC464', 'bankD', 0x118),
    gate = off('amstradCPC464', 'gateArray', 0x273),
    pal = is6128 and off('amstradCPC6128', 'pal', 0x448) or -1,
    reset = off('rvmMachine', 'reset', 0x10),
    mapper = off('rvmMachine', 'mapper', 0x48),
    outF = off('z80', 'outF', 0x68),
    tag = off('z80', 'tag', 0xA8),
  })
end

local SIZES = { 128, 256, 512, 1024, 2048, 4096 }
local function sizeText(s) return s >= 1024 and (math.floor(s / 1024) .. 'MB') or (s .. 'K') end
local function validSize(s)
  s = tonumber(s)
  for _, v in ipairs(SIZES) do if v == s then return s end end
  return 1024
end

local M = device:derive(CLASS)
M.icon = 'rvm_devices_amstradcpc_xmem'
M.slot = 'mem0' -- the X-Mem's slot: one RAM expansion per machine
M.name = NAME

local function message(self, text)
  print('[1MB] ' .. text)
  local c = self.controller
  if c and c.message then pcall(c.message, c, { text = text }) end
end

-- Options panel, opened from the toolbar icon like RVM's X-Mem panel: size and, on a
-- CPC 6128, whether the 6128's own extra 64K is bank 0
local Panel
do
  local okUI, err = pcall(function()
    local color = require 'h.color'
    local layer = require 'ne.view.layer'
    local label = require 'ne.view.label'
    local switch = require 'ne.view.switch'
    local view = require 'ne.view'
    local theme = require 'rvm.theme'

    Panel = layer:derive('rvm.layers.panels.device.ram1mb')

    local function text(t, x, y, size, col)
      return label:new { left = x, top = y, h = size + 4, size = size, text = t, textColor = color:new(col or '#ccc') }
    end

    function Panel.instances:init(a)
      h.combine(self, a)
      Panel.base.instances.init(self, a)
      local dev = self.device
      self.placeHolder = view:new { left = 580, right = 10, top = 60, bottom = 10 }

      self.sizeTitle = text('Size', 10, 60, 22)
      self.sizeNow = text('', 10, 90, 18, '#fb0')
      self.sizeButtons = {}
      for i, s in ipairs(SIZES) do
        local b = theme:button('normal', { left = 10 + (i - 1) * 92, top = 120, w = 85, h = 30,
          title = sizeText(s) })
        b.click = function()
          dev.size = s
          if dev.ctx then lib.r1SetSize(dev.ctx, s) end
          self:updateData()
        end
        self.sizeButtons[i] = b
      end

      self.intTitle = text('CPC 6128', 10, 175, 22)
      self.intSwitch = switch:new { left = 10, top = 205, w = 420, h = 34, onText = 'Bank 0 = the 6128\'s own 64K',
        offText = 'All banks on the expansion', state = dev.internal and true or false }
      self.intSwitch.click = function()
        dev.internal = not dev.internal
        if dev.ctx then lib.r1SetInternal(dev.ctx, dev.internal and 1 or 0) end
      end
      self.note = text('Banks: OUT &7Fxx,&C0..&FF (first 512K), &7Exx (second), ... &78xx (eighth).', 10, 260, 16, '#888')
      self.note2 = text('A size change keeps what fits; a power-on clears the expansion.', 10, 282, 16, '#888')

      self:add(self.placeHolder, self.sizeTitle, self.sizeNow, self.intTitle, self.intSwitch, self.note, self.note2)
      for _, b in ipairs(self.sizeButtons) do self:add(b) end
      return self
    end

    function Panel.instances:updateData()
      local dev = self.device
      local s = dev.ctx and lib.r1Size(dev.ctx) or validSize(dev.size)
      self.sizeNow:setText(sizeText(s) .. ' (' .. math.floor(s / 64) .. ' banks of 64K)')
      self.intSwitch:setState(dev.internal and true or false)
    end
  end)
  if not okUI then
    print('[1MB] options panel unavailable: ' .. tostring(err))
    Panel = nil
  end
end

function M.instances:init(a)
  h.combine(self, a)
  M.base.instances.init(self, a)
  self.name = NAME
  self.size = validSize(self.size)
  self.internal = self.internal and true or false
  local c = self.controller
  if Panel and c and c.addMediaButton then
    local ok, err = pcall(function()
      local color = require 'h.color'
      local button = require 'ne.view.button.imageColor'
      self.button = button:new { region = 'rom', h = 26, w = 20, image = toolbarAtlas,
        normalColor = color:new('#bbb'), overColor = color:new('#fb0') }
      self.panel = Panel:new { left = 0, right = 0, top = 0, bottom = 0, device = self, controller = c }
      self.button.click = function()
        local ok2, e2 = xpcall(function()
          self.panel:updateData()
          c:transition(self.panel)
        end, debug.traceback)
        if not ok2 then print('[1MB] ' .. tostring(e2)) end
      end
      c:addMediaButton(self.button, 'ram1mb', function(ctl) ctl:transition(self.panel) end)
    end)
    if not ok then print('[1MB] options button unavailable: ' .. tostring(err)) end
  end
  return self
end

function M.instances:remove()
  if self.button and self.controller and self.controller.removeMediaButton then
    pcall(self.controller.removeMediaButton, self.controller, self.button, 'ram1mb')
  end
  local b = M.base.instances.remove
  if b then return b(self) end
end

-- A machine with the expansion is saved under a wrapper class (rvm.machine.amstradcpc.ram1mb.cpc6128,
-- ...). The wrapper module (lua/rvm/machine/amstradcpc/ram1mb/*.lua) loads this file (and the M4
-- Board addon, if it is installed) and returns RVM's stock class, so RVM loads the addon at startup
-- and the expansion is in the add-device menu. It also takes the place of the M4's wrapper class,
-- because a machine file has one class and the wrapper loads both addons.
local STOCK = '^rvm%.machine%.amstradcpc%.(cpc[%w%.]+)$'
local M4WRAP = '^rvm%.machine%.amstradcpc%.m4%.(cpc[%w%.]+)$'
local WRAP = 'rvm.machine.amstradcpc.ram1mb.'

local function hasMe(machine)
  for _, d in ipairs(machine.devices or {}) do
    if d._class == M then return true end
  end
  return false
end

local function wrapSave(machine)
  if rawget(machine, '__r1SaveWrapped') then return end
  local orig = machine.saveMachine
  if type(orig) ~= 'function' then return end
  rawset(machine, '__r1SaveWrapped', true)
  rawset(machine, 'saveMachine', function(m, ...)
    local t = orig(m, ...)
    if type(t) == 'table' and type(t.class) == 'string' then
      local stock = t.class:match(STOCK) or t.class:match(M4WRAP)
      if stock and hasMe(m) then t.class = WRAP .. stock end
    end
    return t
  end)
end

-- Add "Memory Expansions > 1MB RAM Expansion" (next to RVM's X-Mem) to the CPC 464/664/6128
-- add-device menu, or "Expansions" if RVM has no such category
local function register()
  local ok, cpc = pcall(require, 'rvm.machine.amstradcpc.cpc464')
  if not ok or type(cpc) ~= 'table' or not cpc.instances or not cpc.instances.devicesAvailable then return end
  local ok2, list = pcall(cpc.instances.devicesAvailable, nil)
  if not ok2 or type(list) ~= 'table' then return end
  local cat, mem
  for _, c in ipairs(list) do
    for _, d in ipairs(c.childs or {}) do
      if d.class == M then return end
    end
    if c.name == 'Memory Expansions' then mem = c end
    if c.name == 'Expansions' then cat = c end
  end
  cat = mem or cat
  if not cat then
    cat = { name = 'Expansions', image = 'rvm_devices_sdhc', childs = {} }
    table.insert(list, cat)
  end
  table.insert(cat.childs, { name = NAME, class = M })
end
register()

function M.instances:configure(machine)
  local class = tostring(machine._className or machine.class or '')
  if class:find('plus') or class:find('gx4000') then
    message(self, NAME .. ': only the CPC 464/664/6128 are supported')
    return
  end
  self.machine = machine
  wrapSave(machine)
  local fresh = not self.ctx
  if fresh then
    local ctx = lib.r1Create(self.size, self.internal and 1 or 0)
    if ctx == nil then
      message(self, NAME .. ': out of memory')
      return
    end
    self.ctx = ctx
  end
  if lib.r1Attach(self.ctx, machine.handle, offsets(class:find('cpc6128') ~= nil)) == 0 then
    message(self, NAME .. ': could not attach to the machine')
    return
  end
  -- a state file passes the expansion's contents in (see save below)
  if fresh and self.snapshot then self:loadSnapshot(self.snapshot) end
end

function M.instances:save(withSnapshot)
  local t = M.base.instances.save(self, withSnapshot)
  t.size, t.internal = self.size, self.internal and true or false
  if withSnapshot and self.ctx then t.snapshot = self:saveSnapshot() end
  return t
end

function M.instances:saveSnapshot()
  local b = M.base.instances.saveSnapshot
  local s = b and b(self) or {}
  if self.ctx then
    local n = lib.r1Size(self.ctx) * 1024
    s.size = math.floor(n / 1024)
    s.config = lib.r1GetConfig(self.ctx)
    s.ram = data:new(lib.r1Mem(self.ctx), n):z()
  end
  return s
end

function M.instances:loadSnapshot(s)
  local b = M.base.instances.loadSnapshot
  if b then pcall(b, self, s) end
  if not (self.ctx and type(s) == 'table') then return end
  if s.size and validSize(s.size) ~= lib.r1Size(self.ctx) then
    self.size = validSize(s.size)
    lib.r1SetSize(self.ctx, self.size)
  end
  if s.ram then
    local ok, err = pcall(function()
      local raw = s.ram:uz()
      ffi.copy(lib.r1Mem(self.ctx), raw.bytes, math.min(lib.r1Size(self.ctx) * 1024, tonumber(raw.sz or raw.size) or 0))
    end)
    if not ok then print('[1MB] could not restore the expansion: ' .. tostring(err)) end
  end
  if s.config then lib.r1SetConfig(self.ctx, tonumber(s.config) or 0) end
end

return M
