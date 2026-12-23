#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Compare a pinned-MAME reference WAV with a core PCM dump by onset timing.

usage: python3 -I tools/audio-onsets.py --reference R.wav --core C.pcm \
           --sound sound.txt --probe-line probe.txt \
           [--control C.wav] [--section-start 1482 --section-end 3600]
       python3 -I tools/audio-onsets.py --self-test

The reference is mono 16-bit 48 kHz. The core dump is interleaved stereo
s16le at 48 kHz. The reference and core are compared over their common prefix;
a length difference beyond one frame is refused. The write cadence is compared
per register class against the committed core probe line. Standard output holds
only path-free key=value lines: no capture directory, home directory, bundle or
capture filename, and no media bytes.

The onset detector is the predeclared one: a 256-sample RMS window with a
128-sample hop, log energy in dB, a threshold at each hop of the local median
plus a multiple of the local MAD plus a fixed dB lift over a centred 1.0 s
window, onsets at upward crossings with a 100 ms minimum gap, and the onset
time at the hop centre. Reference onsets are matched to the nearest unmatched
core onset within +/-33 ms, one-to-one, in reference order.

The threshold lift defaults to the predeclared coefficients: the local median
plus 1.5 times the local MAD plus a 3 dB lift (ONSET_MAD_SCALE=1.5,
ONSET_THRESHOLD_DB=3.0). `--mad-scale` and `--threshold-db` override them for a
sensitivity run, so a calibrated setting is reproducible without editing source.
The predeclared coefficients over-suppress this data because the core's hop
energy is more dynamic than the reference's, leaving only a few matched onsets
and an unreliable drift fit; a sensitivity run may be reported alongside the
declared run, but the declared run is never relabelled as the calibrated one.

The positive control is a time-stretched copy of the captured audio. The
control is matched to the reference at its duration-scaled position (the
expected onset of reference time t is t * duration_ratio) within the same
+/-33 ms window, because a uniform stretch moves every onset by a cumulative
amount larger than the fixed matching window. The control must fail the declared
tolerances before the main comparison is accepted; a control that passes is a
broken detector, not a passing result.

Pitch is reported over frames 1482-3600 from spectral-peak matching (a 4096
sample Hann window with 50% overlap) and, separately, a whole-mix zero-crossing
rate that is printed only as a rejected method. Per-YM-channel balance is
recorded unavailable: the device's channel sample function is static and the
eight channels are summed before PCM, so the tool cannot expose a per-channel
level without new instrumentation.

Exit status is 0 for a completed comparison even when a tolerance fails, 2 for
a refusal, usage error or malformed input, and 1 for an operational failure
such as an unreadable file or a control that does not fail.
"""
import array
import hashlib
import io
import math
import os
import struct
import sys
import tempfile
import wave

SAMPLE_RATE = 48000
FRAME_CYCLES = 167680
CLOCK_HZ = 10000000
SAMPLES_PER_FRAME = FRAME_CYCLES * SAMPLE_RATE / CLOCK_HZ
LENGTH_TOLERANCE = 805
FILE_LIMIT = 1 << 26
SOUND_LINE_LIMIT = 3600
ROUTE_SECONDS = 60.0

ONSET_WINDOW = 256
ONSET_HOP = 128
ONSET_MAD_SCALE = 1.5
ONSET_THRESHOLD_DB = 3.0
ONSET_WINDOW_SECONDS = 1.0
ONSET_MIN_GAP_SECONDS = 0.1
MATCH_TOLERANCE_SECONDS = 0.033

CADENCE_TOLERANCE_EVENTS = 2
CADENCE_TOLERANCE_RATIO = 0.001
ONSET_PCT_TOLERANCE = 2.0
DRIFT_TOLERANCE_FRAMES = 1.0

PITCH_FFT_SIZE = 4096
PITCH_HOP = 2048
PITCH_TOP_PEAKS = 20
PITCH_TOLERANCE_RATIO = 0.02
DEFAULT_SECTION_START = 1482
DEFAULT_SECTION_END = 3600

# Two-sided normal quantiles for alpha=0.05 and power=0.80, hardcoded so the
# tool stays stdlib-only.
Z_ALPHA = 1.959964
Z_POWER = 0.841621

USAGE = ("usage: audio-onsets.py --reference R.wav --core C.pcm"
         " --sound sound.txt --probe-line probe.txt"
         " [--control C.wav] [--section-start N --section-end N]"
         " [--mad-scale FLOAT --threshold-db FLOAT]"
         " | --self-test")

# Bounds for the override options. The declared defaults sit inside them; a
# value outside them is refused rather than run.
MAD_SCALE_MIN = 0.1
MAD_SCALE_MAX = 5.0
THRESHOLD_DB_MIN = 0.0
THRESHOLD_DB_MAX = 20.0


class Refused(Exception):
    pass


class Usage(Exception):
    pass


def bounded_read(path):
    size = os.stat(path).st_size
    if size > FILE_LIMIT:
        raise Refused("an input is too large")
    with open(path, "rb") as stream:
        data = stream.read(FILE_LIMIT + 1)
    if len(data) > FILE_LIMIT:
        raise Refused("an input is too large")
    return data


def read_mono_wav(path):
    data = bounded_read(path)
    digest = hashlib.sha256(data).hexdigest()
    try:
        # Parse the bytes already bounded and digested so the size bound holds
        # for the samples actually measured.
        with wave.open(io.BytesIO(data), "rb") as recording:
            if (recording.getnchannels(), recording.getsampwidth(),
                    recording.getframerate()) != (1, 2, SAMPLE_RATE):
                raise Refused("a capture is not mono 16-bit 48 kHz")
            count = recording.getnframes()
            payload = recording.readframes(count)
    except Refused:
        raise
    except Exception:
        # The wave module raises RuntimeError, struct.error and ValueError on
        # truncated or inconsistent chunks beyond its own wave.Error.
        raise Refused("a capture is not a readable WAV") from None
    if len(payload) != count * 2:
        raise Refused("a capture is truncated")
    samples = array.array("h")
    samples.frombytes(payload)
    if sys.byteorder == "big":
        samples.byteswap()
    return digest, samples


def read_core(path):
    data = bounded_read(path)
    if len(data) % 4 != 0:
        raise Refused("the core dump is not stereo s16le")
    samples = array.array("h")
    samples.frombytes(data)
    if sys.byteorder == "big":
        samples.byteswap()
    return hashlib.sha256(data).hexdigest(), samples


def median(values):
    ordered = sorted(values)
    count = len(ordered)
    if count == 0:
        return 0.0
    middle = count // 2
    if count % 2 == 1:
        return ordered[middle]
    return (ordered[middle - 1] + ordered[middle]) / 2.0


def onset_energies(samples, channels, count):
    energies = []
    index = 0
    while index + ONSET_WINDOW <= count:
        total = 0.0
        if channels == 1:
            for position in range(index, index + ONSET_WINDOW):
                value = samples[position]
                total += value * value
        else:
            for position in range(index, index + ONSET_WINDOW):
                value = (samples[2 * position] + samples[2 * position + 1]) * 0.5
                total += value * value
        mean_square = total / ONSET_WINDOW
        energies.append(10.0 * math.log10(mean_square + 1e-12))
        index += ONSET_HOP
    return energies


def onset_thresholds(energies, mad_scale=ONSET_MAD_SCALE,
                     threshold_db=ONSET_THRESHOLD_DB):
    count = len(energies)
    radius = int(round(ONSET_WINDOW_SECONDS * SAMPLE_RATE / ONSET_HOP / 2.0))
    thresholds = []
    for index in range(count):
        low = max(0, index - radius)
        high = min(count, index + radius + 1)
        window = energies[low:high]
        middle = median(window)
        deviation = median([abs(value - middle) for value in window])
        thresholds.append(middle + mad_scale * deviation + threshold_db)
    return thresholds


def detect_onsets(samples, channels, count, mad_scale=ONSET_MAD_SCALE,
                  threshold_db=ONSET_THRESHOLD_DB):
    energies = onset_energies(samples, channels, count)
    thresholds = onset_thresholds(energies, mad_scale, threshold_db)
    minimum_gap = int(ONSET_MIN_GAP_SECONDS * SAMPLE_RATE)
    onsets = []
    last = None
    for index in range(1, len(energies)):
        if energies[index - 1] <= thresholds[index - 1] \
                and energies[index] > thresholds[index]:
            sample = index * ONSET_HOP + ONSET_WINDOW // 2
            if last is None or sample - last >= minimum_gap:
                onsets.append(sample)
                last = sample
    return onsets


def match_nearest(reference, core):
    tolerance = MATCH_TOLERANCE_SECONDS * SAMPLE_RATE
    used = [False] * len(core)
    pairs = []
    for ref_sample in reference:
        best = -1
        best_distance = tolerance + 1.0
        for position, core_sample in enumerate(core):
            if used[position]:
                continue
            distance = abs(core_sample - ref_sample)
            if distance <= tolerance and distance < best_distance:
                best_distance = distance
                best = position
        if best >= 0:
            used[best] = True
            pairs.append((ref_sample, core[best]))
    return pairs


def match_scaled(reference, target, scale):
    """Match to the nearest target onset within 33 ms of the scaled position.

    A uniform time-stretch moves each onset by a cumulative amount, so the
    expected position of a reference onset at time t is t * scale; the search
    window stays the declared +/-33 ms around that position. With scale 1 this
    is the plain nearest-in-time match.
    """
    tolerance = MATCH_TOLERANCE_SECONDS * SAMPLE_RATE
    used = [False] * len(target)
    pairs = []
    for ref_sample in reference:
        expected = ref_sample * scale
        best = -1
        best_distance = tolerance + 1.0
        for position, target_sample in enumerate(target):
            if used[position]:
                continue
            distance = abs(target_sample - expected)
            if distance <= tolerance and distance < best_distance:
                best_distance = distance
                best = position
        if best >= 0:
            used[best] = True
            pairs.append((ref_sample, target[best]))
    return pairs


def fit_drift(pairs):
    """Return (drift_frames, mdd_frames) from a linear fit of delta vs time."""
    if len(pairs) < 2:
        return None, None
    xs = [ref / SAMPLE_RATE for ref, _ in pairs]
    ys = [(core - ref) / SAMPLE_RATE for ref, core in pairs]
    count = len(xs)
    mean_x = sum(xs) / count
    mean_y = sum(ys) / count
    sxx = sum((value - mean_x) ** 2 for value in xs)
    if sxx == 0.0:
        return None, None
    sxy = sum((xs[index] - mean_x) * (ys[index] - mean_y)
              for index in range(count))
    slope = sxy / sxx
    drift = slope * ROUTE_SECONDS * SAMPLE_RATE / SAMPLES_PER_FRAME
    mdd = None
    if count > 2:
        intercept = mean_y - slope * mean_x
        rss = sum((ys[index] - (intercept + slope * xs[index])) ** 2
                  for index in range(count))
        sigma = math.sqrt(rss / (count - 2))
        standard_error = sigma / math.sqrt(sxx)
        mdd = (Z_ALPHA + Z_POWER) * standard_error \
            * ROUTE_SECONDS * SAMPLE_RATE / SAMPLES_PER_FRAME
    return drift, mdd


def onset_delta(pairs, duration_seconds):
    if not pairs:
        return None
    deltas = [(core - ref) / SAMPLE_RATE for ref, core in pairs]
    middle = median(deltas)
    largest = max(abs(value) for value in deltas)
    middle_pct = middle / duration_seconds * 100.0
    largest_pct = largest / duration_seconds * 100.0
    return middle, middle_pct, largest, largest_pct


def parse_sound_counts(path):
    data = bounded_read(path)
    try:
        text = data.decode("ascii")
    except UnicodeDecodeError:
        raise Refused("sound.txt holds a malformed write") from None
    lines = text.splitlines()
    if len(lines) > SOUND_LINE_LIMIT:
        raise Refused("sound.txt holds too many lines")
    counts = {0x10: 0, 0x11: 0, 0x12: 0, 0x14: 0}
    bit4 = 0
    bit5 = 0
    pairs = 0
    register = None
    for line in lines:
        tokens = line.split()
        if not tokens or tokens[0] != "S":
            continue
        for token in tokens[2:]:
            if token.startswith("ymreg="):
                try:
                    register = int(token[len("ymreg="):], 16)
                except ValueError:
                    raise Refused("sound.txt holds a malformed write") from None
            elif token.startswith("ymdata="):
                try:
                    value = int(token[len("ymdata="):], 16)
                except ValueError:
                    raise Refused("sound.txt holds a malformed write") from None
                if register is not None:
                    pairs += 1
                    if register in counts:
                        counts[register] += 1
                    if register == 0x14:
                        high = value >> 4
                        if high & 1:
                            bit4 += 1
                        if high & 2:
                            bit5 += 1
                    register = None
    return counts, bit4, bit5, pairs


def parse_probe(path):
    data = bounded_read(path)
    try:
        text = data.decode("ascii")
    except UnicodeDecodeError:
        raise Refused("the probe line is malformed") from None
    fields = {}
    for token in text.split():
        if "=" not in token:
            continue
        key, value = token.split("=", 1)
        fields[key] = value
    needed = ("ym_a", "ym_b", "ym_c14a", "ym_c14b", "ym_writes")
    parsed = {}
    for key in needed:
        if key not in fields:
            raise Refused("the probe line is missing a field")
        try:
            parsed[key] = int(fields[key], 10)
        except ValueError:
            raise Refused("the probe line is malformed") from None
    return parsed


def cadence_line(label, reference, probe):
    if probe is None:
        return (f"cadence {label} reference={reference} probe=unavailable"
                f" delta_events=unavailable margin_events=unavailable"
                f" tolerance_events={CADENCE_TOLERANCE_EVENTS} not-compared")
    delta = abs(reference - probe)
    margin = max(0, CADENCE_TOLERANCE_EVENTS - delta)
    passed = (delta <= CADENCE_TOLERANCE_EVENTS
              or delta <= CADENCE_TOLERANCE_RATIO * reference)
    token = "pass" if passed else "fail"
    return (f"cadence {label} reference={reference} probe={probe}"
            f" delta_events={delta} margin_events={margin}"
            f" tolerance_events={CADENCE_TOLERANCE_EVENTS} {token}")


def cadence_lines(sound_path, probe_path):
    counts, bit4, bit5, pairs = parse_sound_counts(sound_path)
    probe = parse_probe(probe_path)
    return [
        cadence_line("0x10", counts[0x10], probe["ym_a"]),
        cadence_line("0x11", counts[0x11], None),
        cadence_line("0x12", counts[0x12], probe["ym_b"]),
        cadence_line("0x14", counts[0x14], probe["ym_c14a"] + probe["ym_c14b"]),
        cadence_line("total", pairs, probe["ym_writes"] // 2),
    ]


HANN_WINDOW = tuple(
    0.5 - 0.5 * math.cos(2.0 * math.pi * index / PITCH_FFT_SIZE)
    for index in range(PITCH_FFT_SIZE))
FFT_STAGES = {}


def fft_stages(count):
    stages = []
    size = 2
    while size <= count:
        half = size // 2
        angle = -2.0 * math.pi / size
        stages.append((size, half,
                       [complex(math.cos(angle * index), math.sin(angle * index))
                        for index in range(half)]))
        size <<= 1
    return stages


def fft(values):
    count = len(values)
    data = [complex(value, 0.0) for value in values]
    target = 0
    for index in range(1, count):
        bit = count >> 1
        while target & bit:
            target ^= bit
            bit >>= 1
        target |= bit
        if index < target:
            data[index], data[target] = data[target], data[index]
    stages = FFT_STAGES.get(count)
    if stages is None:
        stages = fft_stages(count)
        FFT_STAGES[count] = stages
    for size, half, twiddle in stages:
        for start in range(0, count, size):
            for index in range(half):
                even = data[start + index]
                odd = data[start + index + half] * twiddle[index]
                data[start + index] = even + odd
                data[start + index + half] = even - odd
    return data


def frame_sample_start(frame):
    return (frame - 1) * FRAME_CYCLES * SAMPLE_RATE // CLOCK_HZ


def frame_sample_end(frame):
    return frame * FRAME_CYCLES * SAMPLE_RATE // CLOCK_HZ


def mono_section(samples, channels, start, end):
    if start < 0 or end < start:
        raise Refused("a section frame is out of range")
    if channels == 1:
        return [float(samples[index]) for index in range(start, end)]
    return [(samples[2 * index] + samples[2 * index + 1]) * 0.5
            for index in range(start, end)]


def zero_crossing_rate(mono):
    if len(mono) < 2:
        return 0.0
    crossings = 0
    for index in range(1, len(mono)):
        if mono[index - 1] <= 0.0 < mono[index]:
            crossings += 1
    return crossings / (len(mono) / SAMPLE_RATE)


def averaged_spectrum(mono):
    bins = [0.0] * (PITCH_FFT_SIZE // 2 + 1)
    segments = 0
    start = 0
    while start + PITCH_FFT_SIZE <= len(mono):
        transformed = fft([mono[start + index] * HANN_WINDOW[index]
                           for index in range(PITCH_FFT_SIZE)])
        for index in range(PITCH_FFT_SIZE // 2 + 1):
            value = transformed[index]
            bins[index] += value.real * value.real + value.imag * value.imag
        segments += 1
        start += PITCH_HOP
    if segments == 0:
        return None
    return [value / segments for value in bins]


def local_peaks(spectrum):
    peaks = []
    for index in range(1, len(spectrum) - 1):
        if spectrum[index] > spectrum[index - 1] \
                and spectrum[index] >= spectrum[index + 1]:
            peaks.append((index, spectrum[index]))
    return peaks


def peak_match_fraction(reference_mono, core_mono):
    reference_spectrum = averaged_spectrum(reference_mono)
    core_spectrum = averaged_spectrum(core_mono)
    if reference_spectrum is None or core_spectrum is None:
        return 0, 0
    reference_peaks = sorted(local_peaks(reference_spectrum),
                             key=lambda peak: peak[1], reverse=True)
    core_peaks = local_peaks(core_spectrum)
    top = reference_peaks[:PITCH_TOP_PEAKS]
    matched = 0
    for bin_index, _ in top:
        frequency = bin_index * SAMPLE_RATE / PITCH_FFT_SIZE
        best = None
        for core_bin, _ in core_peaks:
            core_frequency = core_bin * SAMPLE_RATE / PITCH_FFT_SIZE
            if abs(core_frequency - frequency) <= PITCH_TOLERANCE_RATIO * frequency:
                distance = abs(core_frequency - frequency)
                if best is None or distance < best:
                    best = distance
        if best is not None:
            matched += 1
    return matched, len(top)


def pitch_lines(reference_samples, core_samples, compared, start_frame,
                end_frame):
    start = min(compared, frame_sample_start(start_frame))
    end = min(compared, frame_sample_end(end_frame))
    if end - start < PITCH_FFT_SIZE:
        return [
            "pitch zero_crossing reference_hz=unavailable core_hz=unavailable"
            " method=rejected reason=band-shape-artifact",
            f"pitch peak_match matched=0 top={PITCH_TOP_PEAKS} pct=0.00"
            f" tolerance_pct={int(PITCH_TOLERANCE_RATIO * 100)}",
        ]
    reference_mono = mono_section(reference_samples, 1, start, end)
    core_mono = mono_section(core_samples, 2, start, end)
    reference_rate = zero_crossing_rate(reference_mono)
    core_rate = zero_crossing_rate(core_mono)
    matched, top = peak_match_fraction(reference_mono, core_mono)
    pct = 100.0 * matched / top if top else 0.0
    return [
        f"pitch zero_crossing reference_hz={reference_rate:.0f}"
        f" core_hz={core_rate:.0f}"
        f" method=rejected reason=band-shape-artifact",
        f"pitch peak_match matched={matched} top={top} pct={pct:.1f}"
        f" tolerance_pct={int(PITCH_TOLERANCE_RATIO * 100)}",
    ]


def check_silent(samples, channels, count):
    limit = count if channels == 1 else count * 2
    for index in range(limit):
        if samples[index] != 0:
            return
    raise Refused("a capture is silent")


def control_lines(reference_samples, control_samples,
                  mad_scale=ONSET_MAD_SCALE, threshold_db=ONSET_THRESHOLD_DB):
    duration_seconds = len(reference_samples) / SAMPLE_RATE
    check_silent(reference_samples, 1, len(reference_samples))
    check_silent(control_samples, 1, len(control_samples))
    ref_onsets = detect_onsets(reference_samples, 1, len(reference_samples),
                               mad_scale, threshold_db)
    ctrl_onsets = detect_onsets(control_samples, 1, len(control_samples),
                                mad_scale, threshold_db)
    duration_ratio = len(control_samples) / len(reference_samples)
    pairs = match_scaled(ref_onsets, ctrl_onsets, duration_ratio)
    stats = onset_delta(pairs, duration_seconds)
    if stats is None:
        raise Refused("the control produced no matched onsets")
    _, middle_pct, _, _ = stats
    drift, _ = fit_drift(pairs)
    if drift is None:
        raise Refused("the control produced too few matched onsets")
    failed = abs(middle_pct) > ONSET_PCT_TOLERANCE \
        or abs(drift) > DRIFT_TOLERANCE_FRAMES
    return [
        f"control duration_ratio={duration_ratio:.4f}"
        f" onset_median_pct={middle_pct:+.2f}"
        f" drift_frames={drift:+.2f}"
        f" tolerance_pct={ONSET_PCT_TOLERANCE}"
        f" tolerance_frames={DRIFT_TOLERANCE_FRAMES}"
        f" verdict={'fail' if failed else 'pass'}"
    ], failed


def comparison_lines(reference_samples, core_samples, sound_path, probe_path,
                     start_frame=DEFAULT_SECTION_START,
                     end_frame=DEFAULT_SECTION_END,
                     mad_scale=ONSET_MAD_SCALE,
                     threshold_db=ONSET_THRESHOLD_DB):
    reference_total = len(reference_samples)
    core_total = len(core_samples) // 2
    difference = core_total - reference_total
    if abs(difference) > LENGTH_TOLERANCE:
        raise Refused("the captures differ in length beyond one frame")
    compared = min(reference_total, core_total)
    check_silent(reference_samples, 1, compared)
    check_silent(core_samples, 2, compared)
    duration_seconds = compared / SAMPLE_RATE

    ref_onsets = detect_onsets(reference_samples, 1, compared,
                               mad_scale, threshold_db)
    core_onsets = detect_onsets(core_samples, 2, compared,
                                mad_scale, threshold_db)
    pairs = match_nearest(ref_onsets, core_onsets)
    stats = onset_delta(pairs, duration_seconds)
    drift, mdd = fit_drift(pairs)

    lines = [
        f"align compared={compared} reference_samples={reference_total}"
        f" core_samples={core_total} difference={difference:+d}"
        f" bound={LENGTH_TOLERANCE}",
    ]
    lines.extend(cadence_lines(sound_path, probe_path))
    lines.append(
        f"onsets reference={len(ref_onsets)} core={len(core_onsets)}"
        f" matched={len(pairs)} difference={len(core_onsets) - len(ref_onsets):+d}")
    if stats is None:
        lines.append(f"onset delta median_s=unavailable median_pct=unavailable"
                     f" max_s=unavailable max_pct=unavailable"
                     f" tolerance_pct={ONSET_PCT_TOLERANCE} fail")
    else:
        middle, middle_pct, largest, largest_pct = stats
        passed = abs(middle_pct) <= ONSET_PCT_TOLERANCE
        lines.append(
            f"onset delta median_s={middle:+.6f} median_pct={middle_pct:+.2f}"
            f" max_s={largest:.6f} max_pct={largest_pct:.2f}"
            f" tolerance_pct={ONSET_PCT_TOLERANCE}"
            f" {'pass' if passed else 'fail'}")
    if drift is None:
        lines.append(f"drift frames=unavailable"
                     f" tolerance_frames={DRIFT_TOLERANCE_FRAMES} fail")
    else:
        passed = abs(drift) <= DRIFT_TOLERANCE_FRAMES
        lines.append(
            f"drift frames={drift:+.2f}"
            f" tolerance_frames={DRIFT_TOLERANCE_FRAMES}"
            f" {'pass' if passed else 'fail'}")
    if mdd is None:
        lines.append("power alpha=0.05 power=0.80 mdd_frames=unavailable")
    else:
        lines.append(f"power alpha=0.05 power=0.80 mdd_frames={mdd:.2f}")
    lines.extend(pitch_lines(reference_samples, core_samples, compared,
                             start_frame, end_frame))
    lines.append("balance unavailable reason=channel_sample-static mono-mix")
    return lines


def write_wav(path, samples, channels=1, rate=SAMPLE_RATE):
    payload = array.array("h", samples)
    if sys.byteorder == "big":
        payload.byteswap()
    with wave.open(path, "wb") as recording:
        recording.setnchannels(channels)
        recording.setsampwidth(2)
        recording.setframerate(rate)
        recording.writeframes(payload.tobytes())


def write_core(path, samples):
    payload = struct.pack(f"<{len(samples)}h", *samples)
    with open(path, "wb") as stream:
        stream.write(payload)


def remove_tree(path):
    for root, directories, files in os.walk(path, topdown=False):
        for name in files:
            os.remove(os.path.join(root, name))
        for name in directories:
            os.rmdir(os.path.join(root, name))
    os.rmdir(path)


def make_train(onset_samples, total_samples, burst=600, frequency=4000.0,
               amplitude=12000):
    samples = [0] * total_samples
    for start in onset_samples:
        for offset in range(burst):
            position = start + offset
            if position >= total_samples:
                break
            decay = 1.0 - offset / float(burst)
            samples[position] = int(round(
                amplitude * decay
                * math.sin(2.0 * math.pi * frequency * offset / SAMPLE_RATE)))
    return samples


def make_tones(frequencies, total_samples, amplitude=8000):
    samples = [0.0] * total_samples
    for frequency in frequencies:
        for index in range(total_samples):
            samples[index] += amplitude * math.sin(
                2.0 * math.pi * frequency * index / SAMPLE_RATE)
    return [int(round(value)) for value in samples]


def stretch_train(samples, ratio):
    length = int(round(len(samples) * ratio))
    result = []
    for index in range(length):
        source = index / ratio
        left = int(math.floor(source))
        if left + 1 >= len(samples):
            result.append(samples[-1])
            continue
        fraction = source - left
        result.append(int(round(samples[left] * (1.0 - fraction)
                                 + samples[left + 1] * fraction)))
    return result


def interleave(values):
    result = []
    for value in values:
        result.append(value)
        result.append(value)
    return result


def build_fixtures(directory):
    total = SAMPLE_RATE * 10
    onsets = [int(SAMPLE_RATE * (0.5 + 0.45 * index)) for index in range(20)]
    train = make_train(onsets, total)
    stretched = stretch_train(train, 1.0524)
    # A two-frame cumulative drift over the declared 60 s route.
    slope = 2.0 * SAMPLES_PER_FRAME / (SAMPLE_RATE * ROUTE_SECONDS)
    drifted_onsets = [int(round(value * (1.0 + slope)))
                      for value in onsets]
    drifted = make_train(drifted_onsets, total)
    silence = [0] * total

    paths = {
        "train_a": os.path.join(directory, "train-a.wav"),
        "train_b": os.path.join(directory, "train-b.wav"),
        "drifted": os.path.join(directory, "drifted.wav"),
        "stretched": os.path.join(directory, "stretched.wav"),
        "silent": os.path.join(directory, "silent.wav"),
        "truncated": os.path.join(directory, "truncated.wav"),
        "oversized": os.path.join(directory, "oversized.bin"),
        "sound": os.path.join(directory, "sound.txt"),
        "probe": os.path.join(directory, "probe.txt"),
        "onsets": onsets,
    }
    write_wav(paths["train_a"], train)
    write_wav(paths["train_b"], train)
    write_wav(paths["drifted"], drifted)
    write_wav(paths["stretched"], stretched)
    write_wav(paths["silent"], silence)
    with open(paths["train_a"], "rb") as stream:
        good = stream.read()
    with open(paths["truncated"], "wb") as stream:
        stream.write(good[:len(good) - 400])
    with open(paths["oversized"], "wb") as stream:
        stream.truncate(FILE_LIMIT + 1)
    with open(paths["sound"], "w", encoding="ascii") as stream:
        stream.write("S 1 ymreg=10 ymdata=00\n")
        stream.write("S 2 ymreg=12 ymdata=f5\n")
        stream.write("S 3 ymreg=14 ymdata=1f\n")
        stream.write("S 4 ymreg=14 ymdata=2f\n")
        stream.write("S 5 ymreg=20 ymdata=c0\n")
    with open(paths["probe"], "w", encoding="ascii") as stream:
        stream.write("probe ym_a=1 ym_b=1 ym_c14a=1 ym_c14b=1 ym_writes=8\n")
    return paths


def control_onset_detect(paths):
    _, samples = read_mono_wav(paths["train_a"])
    onsets = detect_onsets(samples, 1, len(samples))
    expected = paths["onsets"]
    if abs(len(onsets) - len(expected)) > 2:
        raise AssertionError("the click train onsets were not detected")
    for index, onset in enumerate(onsets[:len(expected)]):
        if abs(onset - expected[index]) > int(0.05 * SAMPLE_RATE):
            raise AssertionError("a detected onset was off by more than 50 ms")


def control_identical(paths):
    _, reference = read_mono_wav(paths["train_a"])
    _, core = read_mono_wav(paths["train_b"])
    lines = comparison_lines(reference, interleave(core), paths["sound"],
                             paths["probe"])
    delta = next(line for line in lines if line.startswith("onset delta "))
    if "pass" not in delta:
        raise AssertionError("an identical pair did not pass the onset delta")
    middle = float(delta.split("median_pct=")[1].split()[0])
    if abs(middle) > 0.01:
        raise AssertionError("an identical pair did not give a zero median")
    drift = next(line for line in lines if line.startswith("drift "))
    if "pass" not in drift:
        raise AssertionError("an identical pair did not pass the drift")
    value = float(drift.split("frames=")[1].split()[0])
    if abs(value) > 0.01:
        raise AssertionError("an identical pair did not give a zero drift")


def control_stretch_fails(paths):
    _, reference = read_mono_wav(paths["train_a"])
    _, stretched = read_mono_wav(paths["stretched"])
    lines, failed = control_lines(reference, stretched)
    line = lines[0]
    if not failed or "verdict=fail" not in line:
        raise AssertionError("a stretched control did not fail")
    middle = float(line.split("onset_median_pct=")[1].split()[0])
    drift = float(line.split("drift_frames=")[1].split()[0])
    if middle <= ONSET_PCT_TOLERANCE:
        raise AssertionError("a stretched control passed the median tolerance")
    if abs(drift) <= DRIFT_TOLERANCE_FRAMES:
        raise AssertionError("a stretched control passed the drift tolerance")


def control_drift_detected(paths):
    _, reference = read_mono_wav(paths["train_a"])
    _, drifted = read_mono_wav(paths["drifted"])
    lines = comparison_lines(reference, interleave(drifted), paths["sound"],
                             paths["probe"])
    drift = next(line for line in lines if line.startswith("drift "))
    value = float(drift.split("frames=")[1].split()[0])
    if abs(value - 2.0) > 0.4:
        raise AssertionError("a two-frame drift was not measured near two frames")
    if "fail" not in drift:
        raise AssertionError("a two-frame drift did not fail the drift tolerance")


def control_silent_refused(paths):
    _, reference = read_mono_wav(paths["train_a"])
    _, silence = read_mono_wav(paths["silent"])
    try:
        comparison_lines(reference, interleave(silence), paths["sound"],
                         paths["probe"])
    except Refused as error:
        if str(error) != "a capture is silent":
            raise AssertionError("a silent capture took the wrong refusal") from None
    else:
        raise AssertionError("a silent capture was not refused")


def control_malformed_refused(paths):
    try:
        read_mono_wav(paths["truncated"])
    except Refused:
        return
    raise AssertionError("a truncated WAV was not refused")


def control_oversized_refused(paths):
    try:
        read_mono_wav(paths["oversized"])
    except Refused as error:
        if str(error) != "an input is too large":
            raise AssertionError("an oversized input took the wrong refusal") from None
    else:
        raise AssertionError("an oversized input was not refused")


def control_section_refused(paths):
    # A zero or negative start must be refused, not wrapped through a negative
    # index; a non-integer is a usage error and an empty or reversed section is
    # out of range. Both map to exit 2 in main.
    bad = (
        {"--section-start": "0"},
        {"--section-start": "-5"},
        {"--section-start": "abc"},
        {"--section-start": "200", "--section-end": "200"},
        {"--section-start": "300", "--section-end": "200"},
    )
    for options in bad:
        try:
            section_frames(options)
        except (Usage, Refused):
            continue
        raise AssertionError("a bad section frame was not refused")
    start, end = section_frames({})
    if (start, end) != (DEFAULT_SECTION_START, DEFAULT_SECTION_END):
        raise AssertionError("the default section was not accepted")


PITCH_TONE_FREQUENCIES = (300, 500, 700, 900, 1100, 1300, 1500, 1700, 1900, 2100)


def control_pitch_peaks_match(paths):
    reference = make_tones(PITCH_TONE_FREQUENCIES, SAMPLE_RATE)
    core = make_tones(PITCH_TONE_FREQUENCIES, SAMPLE_RATE)
    matched, top = peak_match_fraction(reference, core)
    if matched < len(PITCH_TONE_FREQUENCIES):
        raise AssertionError("a matched tone pair did not match every peak")


def control_pitch_detune_lowered(paths):
    reference = make_tones(PITCH_TONE_FREQUENCIES, SAMPLE_RATE)
    matched_pair, _ = peak_match_fraction(reference, reference)
    detuned = make_tones([frequency * 1.05 for frequency in PITCH_TONE_FREQUENCIES],
                         SAMPLE_RATE)
    matched_detuned, _ = peak_match_fraction(reference, detuned)
    if matched_detuned >= matched_pair:
        raise AssertionError("a detuned pair did not lower the match fraction")
    if matched_detuned * 2 > matched_pair:
        raise AssertionError("a detuned pair did not at least halve the match")


def self_test():
    directory = tempfile.mkdtemp(prefix="audio-onsets-")
    try:
        paths = build_fixtures(directory)
        controls = (
            ("onset-detect", control_onset_detect),
            ("identical", control_identical),
            ("stretch-fails", control_stretch_fails),
            ("drift-detected", control_drift_detected),
            ("silent-refused", control_silent_refused),
            ("malformed-wav-refused", control_malformed_refused),
            ("oversized-refused", control_oversized_refused),
            ("section-refused", control_section_refused),
            ("pitch-peaks-match", control_pitch_peaks_match),
            ("pitch-detune-lowered", control_pitch_detune_lowered),
        )
        for name, control in controls:
            try:
                control(paths)
            except Refused as error:
                print(f"self-test failed at {name}: Refused: {error}.",
                      file=sys.stderr)
                return 1
            except OSError:
                print(f"self-test failed at {name}:"
                      " a fixture could not be read or written.", file=sys.stderr)
                return 1
            except AssertionError as error:
                print(f"self-test failed at {name}: {error}", file=sys.stderr)
                return 1
            print(f"control {name} passed")
        print("self-test passed")
        return 0
    finally:
        try:
            remove_tree(directory)
        except OSError:
            pass


def parse_options(arguments):
    options = {}
    valued = ("--reference", "--core", "--sound", "--probe-line", "--control",
              "--section-start", "--section-end", "--mad-scale",
              "--threshold-db")
    index = 0
    while index < len(arguments):
        argument = arguments[index]
        if argument not in valued or index + 1 >= len(arguments):
            raise Usage()
        options[argument] = arguments[index + 1]
        index += 2
    for required in ("--reference", "--core", "--sound", "--probe-line"):
        if required not in options:
            raise Usage()
    return options


def section_frames(options):
    """Return the validated (start, end) section frames.

    A non-integer value is a usage error, and a section that starts before the
    first frame or ends at or before its start is refused, so a zero or
    negative start can never wrap through a negative sample index.
    """
    try:
        start = int(options.get("--section-start", DEFAULT_SECTION_START))
        end = int(options.get("--section-end", DEFAULT_SECTION_END))
    except ValueError:
        raise Usage() from None
    if start < 1 or end <= start:
        raise Refused("a section frame is out of range")
    return start, end


def main(arguments):
    if arguments == ["--self-test"]:
        try:
            return self_test()
        except Exception:
            # Keep a fixture or cleanup failure off the traceback path so the
            # message stays path-free.
            print("Failed: the self-test could not be completed.",
                  file=sys.stderr)
            return 1
    try:
        options = parse_options(arguments)
    except Usage:
        print(USAGE, file=sys.stderr)
        return 2
    try:
        mad_scale = float(options.get("--mad-scale", ONSET_MAD_SCALE))
        threshold_db = float(options.get("--threshold-db", ONSET_THRESHOLD_DB))
    except ValueError:
        print(USAGE, file=sys.stderr)
        return 2
    if not (MAD_SCALE_MIN <= mad_scale <= MAD_SCALE_MAX) \
            or not (THRESHOLD_DB_MIN <= threshold_db <= THRESHOLD_DB_MAX):
        print("Refused: an onset parameter is out of range.", file=sys.stderr)
        return 2
    try:
        start_frame, end_frame = section_frames(options)
    except Usage:
        print(USAGE, file=sys.stderr)
        return 2
    except Refused as error:
        print(f"Refused: {error}.", file=sys.stderr)
        return 2
    try:
        _, reference = read_mono_wav(options["--reference"])
        _, core = read_core(options["--core"])
        lines = []
        if "--control" in options:
            _, control = read_mono_wav(options["--control"])
            control_output, failed = control_lines(reference, control,
                                                   mad_scale, threshold_db)
            for line in control_output:
                print(line)
            if not failed:
                print("Failed: the positive control did not fail.",
                      file=sys.stderr)
                return 1
        lines.extend(comparison_lines(
            reference, core, options["--sound"], options["--probe-line"],
            start_frame, end_frame, mad_scale, threshold_db))
        for line in lines:
            print(line)
    except Refused as error:
        print(f"Refused: {error}.", file=sys.stderr)
        return 2
    except OSError:
        print("Failed: an input could not be read.", file=sys.stderr)
        return 1
    except Exception:
        # Any unanticipated parse or arithmetic failure is a path-free
        # operational failure, never a traceback.
        print("Failed: the comparison could not be completed.", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
