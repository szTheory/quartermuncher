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

The route runs 3,600 frames — a nominal 60 emulated seconds, 60.365 s exactly at
804.864 samples per frame derived from 167,680 cycles at 10 MHz. The tool
extrapolates cumulative drift over the nominal 60 s, which understates it by
about 0.6% against the exact route length; that is negligible beside the
one-frame tolerance. The music window is frames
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
boundaries. The `0x14` bit-4 and bit-5 clears are counted from the high nibble
of each `0x14` data byte (bits 4 and 5 of the byte): bit 4 is the even bit and
bit 5 is the next bit.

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

## Positive control

The positive control is a time-stretched copy of the captured reference audio,
made with `ffmpeg -filter:a atempo=0.95`, which lengthens duration by about
1.0524 times while preserving pitch. It is run before the comparison and must
fail the declared tolerances; a control that passes would be a broken detector,
not a passing result. The retained reference is 2,897,281 samples and the
control is 3,049,013 samples, a duration ratio of 1.0524. The control's onsets
are matched to the reference at their duration-scaled position (the expected
onset of reference time t is t times the duration ratio) within the same
+/-33 ms window, because a uniform stretch moves each onset by a cumulative
amount larger than the fixed window.

control duration_ratio=1.0524 onset_median_pct=+3.24 drift_frames=+188.39 tolerance_pct=2.0 tolerance_frames=1.0 verdict=fail

The control fails both declared tolerances: the median onset shift is +3.24%,
above the +/-2% bound, and the cumulative drift is +188.39 frames, far above the
1-frame bound. The drift is close to the amount a 1.0524 stretch produces over
60 seconds (about 188 frames), which is what a real tempo error of that size
should yield. The prototype measured a +2.78% median shift and about 188 frames
of drift for the same control; the recorded figures are the ones this run
produced.

## Comparison

The comparison runs the onset detector over the common prefix of the retained
reference and the retained HEAD-equivalent core PCM, and the write cadence over
the retained per-frame register trace against the committed core probe line.
The reference and core differ by +229 samples, inside the 805-sample bound, so
the comparison uses the common prefix and reports the offset.

align compared=2897281 reference_samples=2897281 core_samples=2897510 difference=+229 bound=805
cadence 0x10 reference=7535 probe=7534 delta_events=1 margin_events=1 tolerance_events=2 pass
cadence 0x11 reference=7535 probe=unavailable delta_events=unavailable margin_events=unavailable tolerance_events=2 not-compared
cadence 0x12 reference=19158 probe=19156 delta_events=2 margin_events=0 tolerance_events=2 pass
cadence 0x14 reference=26693 probe=26692 delta_events=1 margin_events=1 tolerance_events=2 pass
cadence total reference=65969 probe=65968 delta_events=1 margin_events=1 tolerance_events=2 pass
onsets reference=219 core=239 matched=108 difference=+20
onset delta median_s=-0.008000 median_pct=-0.01 max_s=0.032000 max_pct=0.05 tolerance_pct=2.0 pass
drift frames=-0.27 tolerance_frames=1.0 pass
power alpha=0.05 power=0.80 mdd_frames=1.19

The raw onset counts differ: 219 reference against 239 core, a difference of
+20. That difference is the accepted four-operator/envelope band-shape limit,
not a tempo difference. The two captures share the same register write cadence
(above), and their matched onsets agree at a median of -0.008 s (-0.01%). The
verdict therefore rests on the matched deltas and the cumulative drift, not on
the raw count.

Every compared cadence class agrees within the declared +/-2-event tolerance:
0x10, 0x14 and the total differ by one event with a margin of one, 0x12 differs
by two events (a boundary pass at margin 0), and 0x11 is recorded not-compared
because the committed probe line exposes no per-class 0x11 count. The matched
onset median delta is -0.008 s (-0.01%), inside the +/-2% bound, and the
cumulative drift is -0.27 frames over the 60-second route, inside the 1-frame
bound. The minimum detectable drift at 80% power with alpha 0.05 is 1.19 frames,
which exceeds the declared 1-frame drift tolerance, so the recorded drift pass is
not a powered test at that bound: it corroborates the cadence (whose 0.1%
tolerance is about 3.6 frames over the route) but cannot resolve a one-frame
drift on its own.

The onset detector used the predeclared 256-sample RMS window, 128-sample hop,
100 ms gap and centred 1.0 s local statistics. Two threshold settings are
recorded; each run's underlying `onsets`, `drift` and `power` lines are printed
by the committed tool. The declared
setting is the local median plus 1.5 times the local MAD plus 3 dB, and it is
the tool's default. On this data it detects only 59 reference and 24 core
onsets with 3 matched pairs, so its drift fit cannot test a one-frame drift;
that run is recorded as underpowered under `## Detector sensitivity`, neither a
pass nor a fail. The comparison figures above come from the post-hoc calibrated
setting, the local median plus 0.5 times the local MAD plus 2 dB, chosen after
seeing the data. It is a sensitivity analysis, not the predeclared result, and
the Declaration above is not edited to fit it. `## Detector sensitivity`
records both runs.

## Pitch

Pitch is reported over frames 1482-3600 from two independent sources: the PCM
spectral peaks of the two captures, and the existing ymfm-oracle crossings. The
whole-mix upward zero-crossing rate is reported only as a rejected method: on a
polyphonic mix it is dominated by band shape, not pitch, so it must never be
read as a pitch measurement.

pitch peak_match matched=16 top=20 pct=80.0 tolerance_pct=2
pitch zero_crossing reference_hz=1185 core_hz=416 method=rejected reason=band-shape-artifact
pitch oracle=439/439 tolerance=2 pass; timer-a=448/448 exact; timer-b=176/176 exact

The accepted measure is spectral-peak matching: a 4096-sample Hann window with
50% overlap over the section, an averaged power spectrum per capture, the top 20
reference peaks by power, and for each the nearest core peak within +/-2% of its
frequency. Sixteen of the 20 top reference peaks have a core peak within +/-2%,
and the shared fundamentals align. The unmatched high-mid peaks are the accepted
four-operator/envelope timbre limit, not a pitch defect.

The whole-mix zero-crossing rate reads 1185 Hz for the reference against 416 Hz
for the core. That gap is a band-shape artifact (the core's low-frequency excess
and thinner high-mid energy), not a pitch difference, so the method is rejected
and is never reported as pitch. The chip-level pitch control is the oracle: 439
of 439 upward zero crossings at 440 Hz within 2 crossings, with the retail timer
expiries exact at 448 and 176 native samples. The oracle figures are cited from
the committed oracle result and are not rerun here.

## Balance

Per-YM-channel balance is recorded unavailable, not measured. The evidence is in
the device: the per-channel sample function is static, and the eight channels are
summed and divided before any PCM is emitted. A per-YM-channel level therefore
cannot be read from the core's PCM output without new host-only instrumentation,
which this phase does not add. No per-channel balance is claimed.

balance unavailable reason=channel_sample-static mono-mix

The aggregate fallback is the four band shares already produced by the existing
level comparison, run on the retained determinism pairs (the two reference
captures are byte-identical and the two core dumps are byte-identical). Each
band carries the reference share, the core share, the delta in dB and the
declared +/-3 dB token.

balance band 20-200 reference_share=0.405348 core_share=0.776997 delta_db=+2.83 tolerance_db=3.0 band=pass
balance band 200-2000 reference_share=0.475246 core_share=0.199857 delta_db=-3.76 tolerance_db=3.0 band=fail
balance band 2000-8000 reference_share=0.116795 core_share=0.021528 delta_db=-7.34 tolerance_db=3.0 band=fail
balance band 8000-20000 reference_share=0.002611 core_share=0.001619 delta_db=-2.08 tolerance_db=3.0 band=pass

The 20-200 Hz and 8000-20000 Hz bands pass the +/-3 dB band tolerance; the
200-2000 Hz and 2000-8000 Hz bands fail it, by -3.76 dB and -7.34 dB. This is the
accepted four-operator/envelope band-shape limit, reported as aggregate shares
rather than a per-channel balance, and it is not a tempo finding.

The owner's Deck pass with preview.4 heard music that seemed possibly quieter
than the effects, with no clear defect. That is recorded here as context only: it
is a loudness observation, not a tempo claim. This phase does not reopen loudness
or timbre; the tempo verdict rests on the write cadence and the matched onset
timing recorded above.

## Detector sensitivity

The detector is run twice on the same retained captures with the same window,
hop, gap, matching and section. The declared run uses the predeclared
coefficients and the tool's default; the calibrated run passes explicit
`--mad-scale 0.5 --threshold-db 2.0` overrides, so the calibrated result is
reproducible without editing source. Each `sensitivity ...` line is assembled
from that run's printed `onsets`, `drift` and `power` lines; the tool does not
emit a `sensitivity` line or a verdict token itself.

sensitivity declared mad_scale=1.5 threshold_db=3.0 onsets reference=59 core=24 matched=3 drift_frames=-32.85 mdd_frames=3.06 verdict=underpowered
sensitivity calibrated mad_scale=0.5 threshold_db=2.0 onsets reference=219 core=239 matched=108 drift_frames=-0.27 mdd_frames=1.19 verdict=no-divergence

Three matched onsets cannot test a one-frame drift. At 80% power and alpha 0.05
the minimum detectable drift is 3.06 frames, and the fit rests on three points,
so the declared run is recorded as underpowered: it is neither a pass nor a
fail. The calibrated run's coefficients were chosen after seeing the data, so it
is a post-hoc sensitivity analysis and is never treated as the predeclared
result. It shows no divergence (108 matched onsets, -0.27-frame drift, 1.19-frame
minimum detectable drift), which corroborates the write cadence without
replacing it. Its 1.19-frame minimum detectable drift also exceeds the declared
1-frame drift tolerance, so the calibrated drift pass is not a powered test at
that bound either; it corroborates the cadence rather than resolving a one-frame
drift. The primary evidence for the verdict remains the per-frame write
cadence.

## Verdict

verdict=no-change
residual=four-operator/envelope timbre limit (accepted)
claim=agreement with pinned MAME on this route only
absolute_tempo=not-established
source_change=none
onset_evidence=cadence-conclusive;declared-detector-underpowered;sensitivity-no-divergence
evidence=cadence-deltas<=2-events;median-onset<=2pct;drift<=1-frame;control-atempo-fail;pitch-oracle-aligned;balance-unavailable

The verdict is no change. Its primary evidence is the per-frame write cadence
recorded above: every compared class agrees within the declared two-event
tolerance, 0x10, 0x14 and the total differ by one event, 0x12 by two at margin
zero, and 0x11 is not compared because the committed probe line exposes no
per-class count. The matched-onset median is within two percent, the cumulative
drift is under one frame, and the atempo=0.95 control fails both tolerances as
required. Pitch peaks align with the ymfm oracle crossings, and per-channel
balance is unavailable with its reason while the four aggregate band shares are
reported.

The onset measure is corroborative, not primary. The predeclared detector
(default 1.5*MAD + 3 dB) detects only three matched onsets on this data, so it
cannot test a one-frame drift and the declared run is recorded as underpowered,
neither a pass nor a fail. The post-hoc calibrated setting (0.5*MAD + 2 dB)
shows no divergence, but its coefficients were chosen after seeing the data, so
it is a sensitivity analysis and is never treated as the predeclared result.
Both runs are recorded under `## Detector sensitivity`.

The residual is the accepted four-operator/envelope timbre limit: the core's
band shape differs from the reference's, which explains the raw onset-count
difference and the failing mid and high-mid band shares. That limit is not a
tempo finding, and this phase does not reopen timbre or loudness. The verdict
claims only agreement with pinned MAME on this 3,600-frame route. It does not
establish the arcade's absolute tempo. No envelope, waveform, TL, pan or level
parameter changed.
