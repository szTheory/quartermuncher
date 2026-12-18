# Offline ymfm Oracle

This directory holds the procedure and the recorded result for comparing the
project-owned YM2151 (`src/qm_ym2151.c`) against a pinned third-party model. It
is **offline evidence only**. The oracle source is fetched into ignored
`.local/` storage, is never linked into the core, `tools/check.sh`, a package or
a release, and `tools/check.sh` does not invoke this script. The project device
is compiled into the host-only harness so the same register script drives both
models; it is not linked into the shipped core or the gate.

## Pin and license

| Item | Value |
|------|-------|
| Upstream | `github.com/aaronsgiles/ymfm` |
| Commit | `7c14828549bcfc0fde5347aa32518eb25386d68b` (2026-12-10) |
| License | BSD-3-Clause, Copyright (c) 2021 Aaron Giles |

`run.sh` fetches `codeload.github.com/aaronsgiles/ymfm/tar.gz/<commit>` into
`${QM_YMFM_CACHE:-<repo>/.local/ymfm-oracle}` and refuses with status 2 and
`Refused: not the pinned ymfm source.` if any verified file is missing or its
SHA-256 differs. The refusal is path-free.

## Verified files

| File | SHA-256 |
|------|---------|
| `LICENSE` | `2d2e9213c170a9866c616fa85b6da993a6724e10befc61f468ed9bfb84c4691c` |
| `src/ymfm.h` | `f5ab6fed63c8669abab8403e0e93132e1dad0ae4d8e4954e7836ab9e5b228405` |
| `src/ymfm_fm.h` | `351b4cd0e9afc10d1a1b1285ad2dbfc56fd757dfe987f1a15e864bd611da1fe4` |
| `src/ymfm_fm.ipp` | `a0b2af154f0e7b2521fc4306f79caf96e97c42078b2859c7019c0e81b972dde7` |
| `src/ymfm_opm.h` | `cab750257fe757cdab52fcf01917777c2b926ffa4c0aa2c8c9c714784e9aee7b` |
| `src/ymfm_opm.cpp` | `c0ca57d42bdd5b4761b2dc9827d23cf53b9440a0d4e426ae3564d648a204a2ee` |

## Steps

```sh
sh -n tools/ymfm-oracle/run.sh   # syntax first; a refusal is path-free
tools/ymfm-oracle/run.sh
```

The script:

1. Requires a C11 and a C++14 compiler (`CC`, `CXX`). A missing compiler prints
   `Oracle gap: ...` and exits 0; this is not a gate dependency.
2. Fetches the pinned archive if the ignored cache is absent. A missing network
   or download tool also records a gap and exits 0.
3. Treats the archive as untrusted: `tar -tzf` members must contain no leading
   `/`, no `..` component and no member outside `ymfm-<commit>/`; the archive is
   extracted into a freshly created empty directory. An unsafe member is a
   path-free refusal with status 2.
4. Verifies every file hash above; a mismatch is a refusal with status 2.
5. Builds a host-only C++14 harness against `ymfm_opm.cpp` plus the project
   device (`src/qm_ym2151.c`, compiled as C11). The same register script drives
   both: timer A/B expiry indices, the status bytes, the busy window, the keyed
   envelope and the measured 440 Hz crossing count. The harness schedules the
   chip's two timers in master clocks (64 clocks per native sample).
6. Prints one fixed-order line per case. A case that disagrees within its
   declared tolerance prints `MISMATCH`, then `oracle mismatch`, and exits 1.

The harness never reads retail media, never ships and never enters the gate.

## Scope

The comparison checks that the project device and the pinned model agree on
timer A/B expiry indices, the status bytes for both timers and busy, the busy
window, a keyed voice that does not pin at full scale, and a measured 440 Hz
fundamental. The release tail is printed for both models but not required to
match: the project envelope rates are a declared approximation, so the control
only requires the tail to fall silent inside the 2,048-sample window. The
comparison is not a proof of bit-exact PCM equality against MAME; that is out of
scope for the roadmap.

The recorded numbers and date are in [RESULT.md](RESULT.md).
