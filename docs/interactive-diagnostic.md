# Interactive CPS-1 diagnostic

The project-authored fixture proves one standard CPS-1 board path. Run
`tools/check.sh` to exercise it. Project-authored fixture data, source
and generated output are covered by the root Apache-2.0 license.

A caller loads a version 2 QMD0 cartridge, resets the same machine used
by the reset diagnostic, and advances one guest frame per input sample.
Coin and Start reach the guest through the active-low cabinet port. The
guest tracks a held coin, consumes the credit on Start, and moves an
object in response to Right. The object writes become visible through
the vblank latch. The video output is 384 by 224 XRGB8888. Audio output
is signed mono PCM at 48 kHz, with the exact number of samples returned
on each frame.

The scene uses guest-written palette, Scroll1 data and an object
descriptor. It exercises adjacent S224B graphics addresses near the
sprite/Scroll1 range boundary and checks transparent, high and low priority
pixels independently. It covers one Scroll1 layer, the first single-tile
object, and the fixture's CPS-B-04 layer order. Other layers, composite
objects, exact palette-latch timing and mid-frame video effects are outside
the renderer's qualified scope.

The 68000 writes the command at 800180 and the scheduled Z80 reads it at
F008. The authored program selects a YM2151 channel-zero carrier and an
OKIM6295 sample. The 68000, Z80 and output PCM use integer clock ratios.
The YM tone uses a scoped key, pan and level approximation. The OKI path
exercises the one-voice command and bounded sample-table ADPCM decode
with pin 7 high. General FM, timers, sound banking, extra voices and
cycle-level sound matching remain unqualified.

Version 2 keeps the three program members from version 1, expands the
four graphics lanes to 278560 bytes each, then adds a 256-byte Z80 sound
program and a 128-byte sample member. Existing version 1 media continues
to run in the bounded reset path. The private format is preview scope.

Native-fit probes built against libfuturo source and its relocated installed
package both resolved the synthetic control. QuarterMuncher profile discovery
returned the same refusal as an unknown profile. Native integration needs a
registered provider before its caller-buffer ownership, cabinet input mask
and frame timing can be qualified. QuarterMuncher's direct consumer tests
exercise those machine seams independently.

Reference details come from the [pinned CPS-1 driver](https://github.com/mamedev/mame/blob/774a180df2b6ef9c53e48337792256817c50f768/src/mame/capcom/cps1.cpp),
[pinned CPS-B and graphics table](https://github.com/mamedev/mame/blob/774a180df2b6ef9c53e48337792256817c50f768/src/mame/capcom/cps1_v.cpp)
and [Yamaha OPM data sheet](https://map.grauw.nl/resources/sound/yamaha_ym2151_datasheet.pdf).
The generated diagnostic data and implementation are local project work.
