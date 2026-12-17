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
local ports = manager.machine.ioport.ports

-- FNV-1a 64 over consecutive 64-bit words.
local function hash(bytes, format, mask)
  local h = 0xcbf29ce484222325
  local unpack = string.unpack
  for offset = 1, #bytes, 8 do
    h = (h ~ (unpack(format, bytes, offset) & mask)) * 0x100000001b3
  end
  return string.format("%016x", h)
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
  out:write(string.format("F %d pixels=%s layers=%04x video=%04x\n", frame,
            hash(pixels, "<i8", 0x00ffffff00ffffff),
            cps_b:read_u16(0x2e), cps_a:read_u16(0x22)))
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
