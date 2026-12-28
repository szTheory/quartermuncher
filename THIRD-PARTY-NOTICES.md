# Third-party notices

The libretro ABI declarations in `libretro.h`
are copied from the [pinned libretro-common revision](https://github.com/libretro/libretro-common/blob/ae22debd425c33fe355ac2e51d9a140d7e8b3fa6/include/libretro.h).
The file identifies the RetroArch team as copyright holder and includes its
MIT permission notice. The package includes that header as the notice for
the interface declarations. The QuarterMuncher adapter is Apache-2.0.

The Z80 CPU core files in `vendor/z80/` (`z80.c`, `z80.h` and `LICENSE`)
are copied byte-identically from the
[pinned superzazu/z80 revision](https://github.com/superzazu/z80/blob/d64fe10a2274e5e40019b1086bf7d8990cbc5f23/z80.c).
The sources identify Nicolas Allemand as copyright holder and
`vendor/z80/LICENSE` carries the MIT permission notice. File SHA-256 values:
`z80.c` `d82e99d025b4ec0d0d0dac29ef83e4bb41c7d2fc15592e13be4057bbf17f0698`,
`z80.h` `d27e46daf7d3c661ace78918fe5315632bc82c79e351126709c541b80e01f5aa`,
`LICENSE` `e1fe7a1f2c90220ad9eff4bdcd3b4059f3897101bcd924c208bfcbe8c38ca6d5`.
The sources are compiled locally with no runtime download, and the packaged
preview includes the MIT notice as `z80-LICENSE`. The QuarterMuncher sound bus
that wraps the core is Apache-2.0. The per-file SPDX map is `vendor/SPDX.txt`;
`tools/check-licenses.sh` verifies it in the gate.

The MAME driver, board data and data sheets linked in the documentation are
hardware references. No MAME source file or commercial asset is in the bundle.
What the core reproduces from MAME's sound device is attributed below.
RetroArch is installed independently for qualification and use.

The tables in `qm_ym2151.c` are computed by this project: a quarter sine, the
total-level and sustain-level gains and the note frequencies. A comparison with
the sine, power, phase-step and detune tables of
[ymfm](https://github.com/aaronsgiles/ymfm), which serves only as an offline
reference, found no copied data.

## MAME behaviour reproduced in `qm_oki.c`

`qm_oki.c` is this project's own M6295-compatible device. Its command state
machine, phrase entry layout and ADPCM step and volume tables are reproduced
from two files of [MAME](https://github.com/mamedev/mame) at tag `mame0289`:

- [`okim6295.cpp`](https://github.com/mamedev/mame/blob/mame0289/src/devices/sound/okim6295.cpp),
  BSD-3-Clause, copyright holders Mirko Buffoni and Aaron Giles.
- [`okiadpcm.cpp`](https://github.com/mamedev/mame/blob/mame0289/src/devices/sound/okiadpcm.cpp),
  BSD-3-Clause, copyright holders Andrew Gardner and Aaron Giles.

Those portions are used under this license:

```text
BSD 3-Clause License

Copyright (c) Mirko Buffoni, Aaron Giles, Andrew Gardner

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions are met:

1. Redistributions of source code must retain the above copyright notice, this
   list of conditions and the following disclaimer.

2. Redistributions in binary form must reproduce the above copyright notice,
   this list of conditions and the following disclaimer in the documentation
   and/or other materials provided with the distribution.

3. Neither the name of the copyright holder nor the names of its
   contributors may be used to endorse or promote products derived from
   this software without specific prior written permission.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE
FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER
CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY,
OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
```
