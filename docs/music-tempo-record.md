# Music-Tempo Record

This record compares Final Fight's music write cadence and audible onset timing
against pinned MAME on one declared route. It carries counts, digests, dates
and key=value lines only: no capture directory, no home directory, no capture
or bundle filename and no media bytes. A pass claims only agreement with pinned
MAME on this route; it does not establish the arcade's absolute tempo.

## Declaration

The method was predeclared on 2026-12-23 before any tempo-related source change
and before any measurement. The full predeclaration is the phase method file.

Declared: 2026-12-23

phase_base=f329c6ea6b9fe40b5158d561bb635a20e2bc5bfa
route=tools/ffight-play.route frames=3600
window=frames 1482-3600
classes=0x10 0x11 0x12 0x14 total
onset=256-sample RMS window 128-sample hop median+1.5*MAD+3 dB 100 ms gap
matching=+/-33 ms nearest one-to-one
tolerance cadence=+/-0.1% or +/-2 events; median onset=+/-2%; cumulative drift<=1 frame
control=atempo=0.95 (1.0524x duration) must fail
source_change=none

The route runs 3,600 frames, which is 60 emulated seconds at 804.864 samples per
frame derived from 167,680 cycles at 10 MHz. The music window is frames
1482-3600: the first section mark through the end of the route. The positive
control is a time-stretched copy of the captured audio made with
`ffmpeg -filter:a atempo=0.95`; it must fail the median-onset and
cumulative-drift tolerances before the main comparison is accepted.

## Probe

The cheap probe is read-only. It recomputes the retained reference class counts
from the per-frame register trace and reads five named fields from the
committed core probe line. No emulator source changed.

reference wav sha256=35c1e713a3188426164373f49c1adf39a02876257ceb585072033922fb2590af
reference trace sha256=f1c6fcffa7e920a22a5d854db8e90eedce0e0c74b33135428991c8ce777d473c
reference trace lines=3600

reference class 0x10=7535
reference class 0x11=7535
reference class 0x12=19158
reference class 0x14=26693
reference class 0x14 bit4=7535
reference class 0x14 bit5=19157
reference class total=60921
reference pair total=65969

probe field ym_a=7534
probe field ym_b=19156
probe field ym_c14a=7535
probe field ym_c14b=19157
probe field ym_writes=131936

Each `ymreg=` is paired with the next `ymdata=` in event order across line
boundaries. The `0x14` bit-4 and bit-5 clears are counted from the low nibble of
each `0x14` data byte: bit 4 is the even bit and bit 5 is the next bit.

### Probe limitation

The committed probe line exposes ym_a, ym_b, ym_c14a, ym_c14b and ym_writes but
no per-class 0x10/0x11/0x12 count. Register 0x11 therefore cannot be compared at
all, and 0x10 and 0x12 are compared through ym_a and ym_b respectively. The
reference counts for 0x10 and 0x12 come from the retained trace; the probe
fields come from the committed line, and the mapping is declared rather than
inferred per run.

## Probe cadence

Each reference class is mapped to its probe field. `delta_events` is the
absolute difference between the reference count and the probe-derived count.
`margin_events` is the remaining room to the declared +/-2-event tolerance.

| Reference class | Probe field | Reference | Probe | delta_events | margin_events | Result |
|-----------------|-------------|-----------|-------|--------------|---------------|--------|
| 0x10 | ym_a | 7535 | 7534 | 1 | 1 | pass |
| 0x11 | unavailable | 7535 | unavailable | unavailable | unavailable | not compared |
| 0x12 | ym_b | 19158 | 19156 | 2 | 0 | boundary pass |
| 0x14 | ym_c14a + ym_c14b | 26693 | 26692 | 1 | 1 | pass |
| 0x14 bit4 | ym_c14a | 7535 | 7535 | 0 | 2 | pass, exact |
| 0x14 bit5 | ym_c14b | 19157 | 19157 | 0 | 2 | pass, exact |
| total pairs | ym_writes / 2 | 65969 | 65968 | 1 | 1 | pass |

cadence 0x10 count=7535 probe=7534 delta_events=1 margin_events=1 pass
cadence 0x11 count=7535 probe=unavailable delta_events=unavailable margin_events=unavailable not-compared
cadence 0x12 count=19158 probe=19156 delta_events=2 margin_events=0 boundary-pass
cadence 0x14 count=26693 probe=26692 delta_events=1 margin_events=1 pass
cadence 0x14 bit4 count=7535 probe=7535 delta_events=0 margin_events=2 pass
cadence 0x14 bit5 count=19157 probe=19157 delta_events=0 margin_events=2 pass
cadence total-pairs count=65969 probe=65968 delta_events=1 margin_events=1 pass

A delta of 2 is a boundary pass under the declared +/-2-event tolerance, not a
comfortable one, so its margin is recorded as 0 rather than rounded up. Register
0x11 is recorded unavailable, not passed: the probe line has no per-class 0x11
count to compare against. `ym_writes` counts address and data writes, so the
pair count is half the raw field, and the one-pair difference is two bus writes.

## Probe control

The probe tolerance control is planted, not assumed. The retained reference
trace was copied to a temporary directory, the 0x12 data count was increased by
five events, and the same per-class comparison rule was run over the copy. The
rule refused the copy: 0x12 read 19163 against the probe's 19156, a delta of 7
events, above the declared +/-2-event tolerance.

control probe-out-of-tolerance=fail (as required)

The real trace was accepted by the same rule before the planted copy was
refused, so the control distinguishes a working comparison from one that accepts
anything. The method and the Declaration above are unchanged; this section is an
append.
