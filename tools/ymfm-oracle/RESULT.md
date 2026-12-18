# ymfm Oracle Result

- **Recorded:** 2026-12-18
- **ymfm commit:** `7c14828549bcfc0fde5347aa32518eb25386d68b` (BSD-3-Clause)
- **Command:** `tools/ymfm-oracle/run.sh`
- **Harness:** host-only C++14; the pinned ymfm model and the project device
  (`src/qm_ym2151.c`, C11) driven by the same register script; one native OPM
  sample per 64 master clocks

## Comparison numbers

| Case | ymfm | Project | Tolerance | Result |
|------|------|---------|-----------|--------|
| `timer-a-expiry` | 448 native samples | 448 | exact | ok |
| `timer-b-expiry` | 176 native samples | 176 | exact | ok |
| `status-both` | `0x03` | `0x03` | exact | ok |
| `status-idle` | `0x00` | `0x00` | exact | ok |
| `status-busy` | `0x80` | `0x80` | exact | ok |
| `busy-window-samples` | 1 | 1 | exact | ok |
| `envelope-full-scale` | 0 | 0 | exact | ok |
| `envelope-keyed-first` | 1 | 3 | 2 samples | ok |
| `envelope-release-last` | 213 | 250 | project in 1..2048 | ok |
| `pitch-crossings-440hz` | 439 | 439 | 2 crossings | ok |

Script output ended with `oracle complete` (exit 0). `envelope-release-last`
prints both values with `declared-difference`: the project envelope rates are a
declared approximation and are not required to match sample-for-sample.

## Reading

The retail timer values `TA = 576` and `TB = 245` produce the declared periods
`1024 - 576 = 448` and `16 * (256 - 245) = 176` native samples in both models,
and both flags hold in the status byte at the same indices. Busy is visible
immediately after a data write and clears after one native sample in both. The
same keyed voice (key code `0x4A`, MUL 1, algorithm 7) measures 439 upward zero
crossings in one native second in both models, confirming the block-4 pitch
table and the `2^(octave - 4)` shift rather than the earlier four-octave-high
path. The project release tail falls silent at native sample 250, inside the
project's 2,048-sample window; ymfm's is 213, a declared difference.

This is an offline shape and interaction comparison, not bit-exact PCM equality
with MAME. The fetched source and build products stay in ignored `.local/`;
only this record, the README and `run.sh` are committed.
