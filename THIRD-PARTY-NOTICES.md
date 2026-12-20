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
hardware references. Their code and commercial assets are absent from the
bundle. RetroArch is installed independently for qualification and use.
