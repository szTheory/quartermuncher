# Board reset diagnostic

The Phase 1 diagnostic exercises a standard 10 MHz non-QSound CPS-1 board
profile, informed by the Final Fight World set 1 configuration. The authored
fixture reaches two distinct RAM markers with bounded guest time. The device
model currently executes the supervisor instruction paths used by this
diagnostic. Commercial sets, video output, cabinet input and sound are
outside the Phase 1 interface.

## Run from source

Use `tools/check.sh` from the checkout. It builds two C11 runners with
strict compiler diagnostics. To run with ASan and UBSan, set
`QM_CHECK_SANITIZE=1`. To include Clang static analysis, set
`CC=clang QM_CHECK_ANALYZE=1`. The gate generates all diagnostic bytes in
memory and uses an automatically cleaned build directory.

A caller creates a machine, admits the authored cartridge with a pointer
and length, releases its buffer, and resets. Rejected media preserves the
previous cartridge and active machine. Run deadlines are absolute in
elapsed 68000 cycles since reset. Each call advances by at most 10 million
cycles and returns the exact elapsed time. An in-flight instruction or
exception resumes on the next call without applying its effects twice.
The runner reports its first fault with guest cycle, PC and an address or
opcode. The work RAM read API does not advance guest time.

The authored program starts at the reset vector. It waits for level 2,
writes `A55A` at `FF0010` from the handler, and returns through the saved
exception frame. The resumed program writes `5AA5` at `FF0012` by cycle
154000. The test also checks the words of the saved frame and a second
raster edge. Masked interrupts, invalid vectors and a damaged return
instruction cannot produce the continuation marker.

## Diagnostic cartridge

The private development format starts with ASCII `QMD0`, version 1,
profile 1, member count 7, and a reserved zero byte. Its seven directory
entries hold numeric IDs in order, three reserved zero bytes, and a
big-endian 32-bit length. The payloads follow in order with no gaps or
trailing bytes.

| Members | Byte count per member | Mapping |
| --- | --- | --- |
| 1–2 | 512 | Even and odd byte lanes of the first program segment |
| 3 | 1024 | The second program segment with source bytes swapped within each word |
| 4–7 | 8 | Four 16-bit lanes in each 64-bit graphics group |

Payload lengths are deliberately small. This format and interface may
change before the preview ships.

## Provenance

The pinned [MAME CPS-1 driver](https://github.com/mamedev/mame/blob/774a180df2b6ef9c53e48337792256817c50f768/src/mame/capcom/cps1.cpp),
[raster constants](https://github.com/mamedev/mame/blob/774a180df2b6ef9c53e48337792256817c50f768/src/mame/capcom/cps1.h)
and [board data](https://github.com/mamedev/mame/blob/774a180df2b6ef9c53e48337792256817c50f768/src/mame/capcom/cps1_v.cpp)
supply the reference mapping, clock ratios and interrupt behavior. The
project's fixture opcodes, byte patterns and generator are authored for
this diagnostic and contain no game or firmware data. No reference code
is redistributed here. The cycle budget uses nominal raster timing and
the implemented 68000 instruction costs. It leaves bus wait states and
sub-instruction timing unqualified.
