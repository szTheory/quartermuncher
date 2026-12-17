-- SPDX-License-Identifier: Apache-2.0
-- Per-frame reference lines and selected raw frames from the pinned MAME.
-- Run through tools/mame-reference.sh, from an empty private directory.
local FRAME_LIMIT = 1789

local wanted = {}
for item in assert(os.getenv("QM_REF_FRAMES"), "QM_REF_FRAMES"):gmatch("[^,]+") do
  local first, last = item:match("^(%d+)%-(%d+)$")
  if not first then
    first = assert(item:match("^%d+$"), "bad frame list")
    last = first
  end
  for n = tonumber(first), tonumber(last) do wanted[n] = true end
end

local screen = manager.machine.screens[":screen"]
local shares = manager.machine.memory.shares
local cps_a = shares[":cps_a_regs"]
local cps_b = shares[":cps_b_regs"]
local space = manager.machine.devices[":maincpu"].spaces["program"]
local ports = manager.machine.ioport.ports

-- The driver preloads some CPS-A registers. Only guest writes are compared, so
-- a register the guest has not written reads as zero, as after our reset.
local written = {}
qm_reference_tap = space:install_write_tap(0x800100, 0x80013f, "qm-cps-a", function(address)
  written[(address - 0x800100) & ~1] = true
end)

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
  return hash(space:read_range(first, last, 64, 8), ">i8", -1)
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
local presses = {}
for name, first, last in (os.getenv("QM_REF_ROUTE") or ""):gmatch("(%w+):(%d+)%-(%d+),") do
  presses[#presses + 1] = { name = name, first = tonumber(first), last = tonumber(last) }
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
    return space:install_read_tap(address, address + 1, "qm-input-" .. address, function(_, data, mask)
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

local out = assert(io.open("frames.txt", "w"))
qm_reference_notifier = emu.add_machine_frame_notifier(function()
  if frame >= FRAME_LIMIT then return end
  frame = frame + 1
  local pixels = screen:pixels() -- first return value only
  assert(#pixels == 384 * 224 * 4, "unexpected screen size")
  out:write(string.format("F %d pixels=%s layers=%04x video=%04x gfx=%s cpsa=%s cpsb=%s work=%s\n",
            frame, hash(pixels, "<i8", 0x00ffffff00ffffff),
            cps_b:read_u16(0x2e), cps_a:read_u16(0x22),
            ram_hash(0x900000, 0x92ffff), register_hash(cps_a, written), register_hash(cps_b),
            ram_hash(0xff0000, 0xffffff)))
  if #presses > 0 then apply(frame + 1) end
  if wanted[frame] then
    local file = assert(io.open("frame-" .. frame .. ".bgra", "wb"))
    file:write(pixels)
    file:close()
  end
  if frame == FRAME_LIMIT then
    out:close()
    if #presses > 0 then write_inputs() end
    print("reference complete")
    manager.machine:exit()
  end
end)
