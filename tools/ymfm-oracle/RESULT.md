# ymfm Oracle Result

- **Recorded:** 2026-12-18
- **ymfm commit:** `7c14828549bcfc0fde5347aa32518eb25386d68b` (BSD-3-Clause)
- **Command:** `tools/ymfm-oracle/run.sh`
- **Harness:** host-only C++14, one native OPM sample per 64 master clocks

## Comparison numbers

| Case | ymfm | Declared expectation | Result |
|------|------|----------------------|--------|
| `timer-a-expiry` | 448 native samples | 448 | ok |
| `timer-b-expiry` | 176 native samples | 176 | ok |
| `status-both` | `0x03` | `0x03` | ok |
| `status-idle` | `0x00` | `0x00` | ok |
| `status-busy` | `0x80` | `0x80` | ok |
| `busy-window-samples` | 1 | 1 | ok |
| `envelope-keyed-first` | 1 | 1 | ok |
| `envelope-full-scale` | 0 | 0 | ok |
| `envelope-release-last` | 210 | 210 | ok |

Script output ended with `oracle complete` (exit 0).

## Reading

The retail timer values `TA = 576` and `TB = 245` produce the declared periods
`1024 - 576 = 448` and `16 * (256 - 245) = 176` native samples, and both flags
hold in the status byte at the same indices the project test asserts. Busy is
visible immediately after a data write and clears after one native sample. A
keyed voice sounds on the first sample, never pins at full scale, and the
release tail falls silent by sample 210, inside the project's 2,048-sample
window.

This is an offline shape comparison, not bit-exact PCM equality with MAME. The
fetched source and build products stay in ignored `.local/`; only this record,
the README and `run.sh` are committed.
