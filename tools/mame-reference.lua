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

local out = assert(io.open("frames.txt", "w"))
local frame = 0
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
  if wanted[frame] then
    local file = assert(io.open("frame-" .. frame .. ".bgra", "wb"))
    file:write(pixels)
    file:close()
  end
  if frame == FRAME_LIMIT then
    out:close()
    print("reference complete")
    manager.machine:exit()
  end
end)
