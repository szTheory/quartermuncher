-- SPDX-License-Identifier: Apache-2.0
-- Per-frame reference lines, sound event lines and selected raw frames from
-- the pinned MAME. Run through tools/mame-reference.sh, from an empty private
-- directory.
local FRAME_LIMIT = 3600

local wanted = {}
for item in assert(os.getenv("QM_REF_FRAMES"), "QM_REF_FRAMES"):gmatch("[^,]+") do
  local first, last = item:match("^(%d+)%-(%d+)$")
  if not first then
    first = assert(item:match("^%d+$"), "bad frame list")
    last = first
  end
  for n = tonumber(first), tonumber(last) do wanted[n] = true end
end

-- Resolve the pinned Lua surface once at load. A missing device, space, bank
-- or save item refuses the run with a path-free line instead of producing an
-- empty event class; nothing falls back to a debug trace or a guessed name.
local machine = manager.machine

local function refuse(what)
  print("Refused: missing " .. what .. ".")
  machine:exit()
  error("reference surface missing")
end

local function device(tag)
  local dev = manager.machine.devices[tag]
  if not dev then refuse("device " .. tag) end
  return dev
end

local function space(dev, tag)
  local found = dev.spaces[tag]
  if not found then refuse("space " .. tag) end
  return found
end

local function item(dev, key)
  local index = dev.items[key]
  if not index then refuse("save item " .. key) end
  return emu.item(index)
end

local maincpu = device(":maincpu")
local audiocpu = device(":audiocpu")
local ym2151 = device(":2151")
local oki = device(":oki")
local soundlatch1 = device(":soundlatch1")
local soundlatch2 = device(":soundlatch2")
local banks = machine.memory and machine.memory.banks
if not banks then refuse("memory banks") end
local audiobank = banks[":audiobank"]
if not audiobank then refuse("bank :audiobank") end

local space_main = space(maincpu, "program")
local space_aud = space(audiocpu, "program")

-- Cached save items. dev.items[key] is a save-item index, never a value; read
-- through emu.item(index) and treat a non-number as absent.
local aud_pc = item(audiocpu, "0/PC")
local aud_irq = item(audiocpu, "0/m_irq_state")
local oki_command = item(oki, "0/m_command")
local oki_pin7 = item(oki, "0/m_pin7_state")
local oki_bank = item(oki, "0/m_cur_bank")
local _ = { ym2151, soundlatch1, soundlatch2, audiobank, oki_command, oki_pin7, oki_bank }

local screen = machine.screens[":screen"]
local shares = machine.memory.shares
local cps_a = shares[":cps_a_regs"]
local cps_b = shares[":cps_b_regs"]
local ports = machine.ioport.ports

-- Fixed sound event buffers, filled before any tap is installed. Tap callbacks
-- store numbers only and never build strings or grow a table, so the frame
-- notifier keeps firing; strings are built in the notifier.
local MAX_EVENTS = 1024
local ev_kind, ev_addr, ev_data, ev_mask = {}, {}, {}, {}
for i = 1, MAX_EVENTS do
  ev_kind[i] = 0
  ev_addr[i] = 0
  ev_data[i] = 0
  ev_mask[i] = 0
end
local ev_count = 0
local ev_overflow = false

-- kind 1: main latch write, 2: Z80 program-space read, 3: Z80 write.
local function record(kind, address, data, mask)
  if ev_count >= MAX_EVENTS then
    ev_overflow = true
    return
  end
  ev_count = ev_count + 1
  ev_kind[ev_count] = kind
  ev_addr[ev_count] = address
  ev_data[ev_count] = data
  ev_mask[ev_count] = mask
end

-- The driver preloads some CPS-A registers. Only guest writes are compared, so
-- a register the guest has not written reads as zero, as after our reset. One
-- wide main-CPU tap dispatches CPS-A writes and sound-latch writes; a narrow
-- latch tap is not installed because it records nothing at this pin.
-- Every possible CPS-A offset is seeded false before the tap is installed, so
-- the tap only overwrites existing keys and never grows a table inside a
-- callback (which silently stops the frame notifier at this pin).
local written = {}
for offset = 0, 0x3e, 2 do written[offset] = false end
qm_reference_tap = space_main:install_write_tap(0x800000, 0x8001ff, "qm-main-w",
  function(address, data, mask)
    if address >= 0x800100 and address <= 0x80013f then
      written[(address - 0x800100) & ~1] = true
    end
    if address >= 0x800180 and address <= 0x80018f then
      record(1, address, data, mask)
    end
  end)

-- The Z80 sound map places the YM2151 at 0xf000-0xf001, the OKI at 0xf002,
-- the bank select at 0xf004, pin 7 at 0xf006 and the latches at 0xf008/0xf00a.
qm_reference_sound = {
  space_aud:install_read_tap(0xf000, 0xf00f, "qm-aud-r", function(address, data, mask)
    record(2, address, data, mask)
  end),
  space_aud:install_write_tap(0xf000, 0xf00f, "qm-aud-w", function(address, data, mask)
    record(3, address, data, mask)
  end),
}

-- FNV-1a 64 over consecutive little-endian 64-bit words of bytes in guest
-- order, the same definition as in tools/qm-checkpoint.c.
local function hash(bytes, format, mask)
  local h = 0xcbf29ce484222325
  local unpack = string.unpack
  for offset = 1, #bytes, 8 do
    h = (h ~ (unpack(format, bytes, offset) & mask)) * 0x100000001b3
  end
  return string.format("%016x", h)
end

-- 64-bit reads arrive packed with their bytes reversed, so ">i8" yields the
-- little-endian word of the guest bytes.
local function ram_hash(first, last)
  return hash(space_main:read_range(first, last, 64, 8), ">i8", -1)
end

local function register_hash(share, guest_written)
  local words = {}
  for offset = 0, 62, 2 do
    local value = 0
    if not guest_written or guest_written[offset] then value = share:read_u16(offset) end
    words[#words + 1] = string.pack(">I2", value)
  end
  return hash(table.concat(words), "<i8", -1)
end

print(string.format("DSWA/B/C=%02x %02x %02x IN0=%02x IN1=%04x",
      ports[":DSWA"]:read() & 0xff, ports[":DSWB"]:read() & 0xff, ports[":DSWC"]:read() & 0xff,
      ports[":IN0"]:read() & 0xff, ports[":IN1"]:read() & 0xffff))

-- Scripted presses of a route, "CONTROL:FIRST-LAST," with inclusive apply
-- frames. A value applied for frame f is first seen by the guest after the
-- notifier for frame f, so the notifier for frame f applies frame f + 1.
-- Player bits are the low byte of 800000; coin and start are in the high byte
-- at 800018. All are active low.
local controls = {
  coin = { ":IN0", "Coin 1", 0x800018, 0x0100 },
  start = { ":IN0", "1 Player Start", 0x800018, 0x1000 },
  right = { ":IN1", "P1 Right", 0x800000, 0x0001 },
  left = { ":IN1", "P1 Left", 0x800000, 0x0002 },
  down = { ":IN1", "P1 Down", 0x800000, 0x0004 },
  up = { ":IN1", "P1 Up", 0x800000, 0x0008 },
  b1 = { ":IN1", "P1 Button 1", 0x800000, 0x0010 },
  b2 = { ":IN1", "P1 Button 2", 0x800000, 0x0020 },
}
-- Every press table is seeded with `seen = false` before any tap is installed,
-- so the input read tap only overwrites an existing key and never grows a table
-- inside a callback (the class that silently stops the frame notifier at this
-- pin). A press is "seen" only when the tap replaces false with a frame number.
local presses = {}
for name, first, last in (os.getenv("QM_REF_ROUTE") or ""):gmatch("(%w+):(%d+)%-(%d+),") do
  presses[#presses + 1] = { name = name, first = tonumber(first), last = tonumber(last), seen = false }
end

local frame = 0

-- Merge by control name: two ranges for one control must not release each other.
local function apply(f)
  local down = {}
  for _, press in ipairs(presses) do
    down[press.name] = down[press.name] or (f >= press.first and f <= press.last)
  end
  for name, value in pairs(down) do
    local control = controls[name]
    ports[control[1]].fields[control[2]]:set_value(value and 1 or 0)
  end
end

-- Evidence that the guest read each press: the matching bit read as cleared
-- while the completed notifier count was inside the press range.
if #presses > 0 then
  local function watch(address)
    return space_main:install_read_tap(address, address + 1, "qm-input-" .. address, function(_, data, mask)
      for _, press in ipairs(presses) do
        local control = controls[press.name]
        if not press.seen and control[3] == address and frame >= press.first and
            frame <= press.last + 1 and mask & control[4] ~= 0 and data & control[4] == 0 then
          press.seen = frame
        end
      end
    end)
  end
  qm_reference_inputs = { watch(0x800000), watch(0x800018) }
  apply(1)
end

local function write_inputs()
  local file = assert(io.open("inputs.txt", "w"))
  for _, press in ipairs(presses) do
    if press.seen then
      file:write(string.format("seen %s %d-%d frame=%d\n", press.name, press.first, press.last, press.seen))
    else
      file:write(string.format("unseen %s %d-%d\n", press.name, press.first, press.last))
    end
  end
  file:close()
end

-- Write one S line in event order: the frame's audiocpu PC and IRQ summary,
-- then the recorded records, or "none" when the frame holds no event.
local sound = assert(io.open("sound.txt", "w"))
local function write_sound(f, pc, irq)
  local parts = {}
  parts[1] = string.format("S %d pc=%04x irq=%d", f, pc & 0xffff, irq)
  for i = 1, ev_count do
    local address, data, mask, kind = ev_addr[i], ev_data[i], ev_mask[i], ev_kind[i]
    if kind == 1 then
      parts[#parts + 1] = string.format("latch=%06x:%04x:%04x", address, mask, data)
    elseif kind == 2 then
      parts[#parts + 1] = string.format("z80r=%04x:%02x", address, mask)
      if address == 0xf000 or address == 0xf001 then
        parts[#parts + 1] = string.format("ymread=%04x:%02x", address, data)
      elseif address == 0xf002 then
        parts[#parts + 1] = string.format("okistatus=%02x", data)
      elseif address == 0xf008 or address == 0xf00a then
        parts[#parts + 1] = string.format("latchread=%04x:%02x", address, data)
      end
    else
      parts[#parts + 1] = string.format("z80w=%04x:%02x:%02x", address, data, mask)
      if address == 0xf000 then
        parts[#parts + 1] = string.format("ymreg=%02x", data)
      elseif address == 0xf001 then
        parts[#parts + 1] = string.format("ymdata=%02x", data)
      elseif address == 0xf002 then
        parts[#parts + 1] = string.format("okicmd=%02x", data)
      elseif address == 0xf004 then
        parts[#parts + 1] = string.format("bank=%02x", data)
      elseif address == 0xf006 then
        parts[#parts + 1] = string.format("pin7=%02x", data)
      end
    end
  end
  if irq ~= 0 then
    parts[#parts + 1] = string.format("ymirq=%d", irq)
  end
  if #parts == 1 then parts[2] = "none" end
  sound:write(table.concat(parts, " "), "\n")
end

local out = assert(io.open("frames.txt", "w"))
qm_reference_notifier = emu.add_machine_frame_notifier(function()
  if frame >= FRAME_LIMIT then return end
  frame = frame + 1
  if ev_overflow then
    print("Refused: sound event buffer overflow.")
    out:close()
    sound:close()
    machine:exit()
    return
  end
  local pc = math.tointeger(tonumber(aud_pc:read(0)) or -1) or -1
  local irq = math.tointeger(tonumber(aud_irq:read(0)) or 0) or 0
  local pixels = screen:pixels() -- first return value only
  assert(#pixels == 384 * 224 * 4, "unexpected screen size")
  out:write(string.format("F %d pixels=%s layers=%04x video=%04x gfx=%s cpsa=%s cpsb=%s work=%s\n",
            frame, hash(pixels, "<i8", 0x00ffffff00ffffff),
            cps_b:read_u16(0x2e), cps_a:read_u16(0x22),
            ram_hash(0x900000, 0x92ffff), register_hash(cps_a, written), register_hash(cps_b),
            ram_hash(0xff0000, 0xffffff)))
  write_sound(frame, pc, irq)
  ev_count = 0
  if #presses > 0 then apply(frame + 1) end
  if wanted[frame] then
    local file = assert(io.open("frame-" .. frame .. ".bgra", "wb"))
    file:write(pixels)
    file:close()
  end
  if frame == FRAME_LIMIT then
    out:close()
    sound:close()
    if #presses > 0 then write_inputs() end
    print("reference complete")
    manager.machine:exit()
  end
end)
