#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Compare a pinned-MAME reference WAV with a core PCM dump.

usage: python3 -I tools/audio-compare.py --reference R1.wav R2.wav \
           --core C1.pcm C2.pcm --sound sound.txt
       python3 -I tools/audio-compare.py --self-test

The reference is mono 16-bit 48 kHz. The core dump is interleaved stereo
s16le at 48 kHz. Both determinism pairs must agree byte for byte before any
measurement is printed. Standard output holds only path-free key=value lines.

Band shares are scale-invariant: each share is a band's power divided by the
sum of the four bands' power, so the peak normalization cancels in the ratio.
A pan window whose core peak is zero carries a vacuous L/R equality and is
still reported with its peak.

Exit status is 0 for a completed comparison even when a tolerance fails, 2
for a refusal, usage error or malformed input, and 1 for an operational
failure such as an unreadable file.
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
LENGTH_TOLERANCE = 805
PEAK_TOLERANCE_DB = 1.5
RMS_TOLERANCE_DB = 1.5
BAND_TOLERANCE_DB = 3.0
BANDS = ((20, 200), (200, 2000), (2000, 8000), (8000, 20000))
WELCH_SEGMENT = 4096
WELCH_HOP = 2048
FILE_LIMIT = 1 << 26
SOUND_LINE_LIMIT = 3600

WELCH_WINDOW = tuple(0.5 - 0.5 * math.cos(2.0 * math.pi * index / WELCH_SEGMENT)
                     for index in range(WELCH_SEGMENT))
BIN_BANDS = tuple(
    next((position for position, (low, high) in enumerate(BANDS)
          if low <= (index + 0.5) * SAMPLE_RATE / WELCH_SEGMENT < high), None)
    for index in range(WELCH_SEGMENT // 2 + 1))
FFT_STAGES = {}

USAGE = ("usage: audio-compare.py --reference R1 R2 --core C1 C2 --sound PATH"
         " | --self-test")


class Refused(Exception):
    pass


def same_file(first, second):
    if os.path.realpath(first) == os.path.realpath(second):
        return True
    try:
        return os.path.samefile(first, second)
    except OSError:
        return False


def bounded_read(path):
    size = os.stat(path).st_size
    if size > FILE_LIMIT:
        raise Refused("an input is too large")
    with open(path, "rb") as stream:
        data = stream.read(FILE_LIMIT + 1)
    if len(data) > FILE_LIMIT:
        raise Refused("an input is too large")
    return data


def read_reference(path):
    data = bounded_read(path)
    digest = hashlib.sha256(data).hexdigest()
    try:
        # Parse the bytes already bounded and digested, so the determinism gate
        # covers the samples actually measured and the size bound still holds.
        with wave.open(io.BytesIO(data), "rb") as recording:
            if (recording.getnchannels(), recording.getsampwidth(),
                    recording.getframerate()) != (1, 2, SAMPLE_RATE):
                raise Refused("the reference is not mono 16-bit 48 kHz")
            count = recording.getnframes()
            payload = recording.readframes(count)
    except Refused:
        raise
    except Exception:
        # The wave module raises RuntimeError, struct.error and ValueError on
        # truncated or inconsistent chunks beyond its own wave.Error.
        raise Refused("the reference is not a readable WAV") from None
    if len(payload) != count * 2:
        raise Refused("the reference is truncated")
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


def reference_level(samples, count):
    peak = 0
    total = 0
    for index in range(count):
        value = samples[index]
        magnitude = -value if value < 0 else value
        if magnitude > peak:
            peak = magnitude
        total += value * value
    return peak, total


def core_level(samples, count):
    peak = 0
    total = 0
    differing = 0
    for index in range(count):
        left = samples[2 * index]
        right = samples[2 * index + 1]
        if left != right:
            differing += 1
        magnitude = -left if left < 0 else left
        if magnitude > peak:
            peak = magnitude
        total += left * left
        magnitude = -right if right < 0 else right
        if magnitude > peak:
            peak = magnitude
        total += right * right
    return peak, total, differing


def dbfs(value):
    return 20.0 * math.log10(value / 32768.0)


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


def welch_powers(mono, peak):
    scale = 1.0 / peak
    powers = [0.0, 0.0, 0.0, 0.0]
    start = 0
    while start + WELCH_SEGMENT <= len(mono):
        segment = mono[start:start + WELCH_SEGMENT]
        mean = sum(segment) / WELCH_SEGMENT
        transformed = fft([(segment[index] - mean) * WELCH_WINDOW[index] * scale
                           for index in range(WELCH_SEGMENT)])
        for index, band in enumerate(BIN_BANDS):
            if band is not None:
                value = transformed[index]
                powers[band] += value.real * value.real + value.imag * value.imag
        start += WELCH_HOP
    return powers


def band_shares(samples, count, channels):
    if count < WELCH_SEGMENT:
        raise Refused("the captures are too short for the band analysis")
    if channels == 1:
        mono = [float(samples[index]) for index in range(count)]
    else:
        mono = [(samples[2 * index] + samples[2 * index + 1]) / 2.0
                for index in range(count)]
    peak = max(abs(value) for value in mono)
    if peak == 0.0:
        raise Refused("a capture is silent")
    powers = welch_powers(mono, peak)
    total = sum(powers)
    if total == 0.0:
        raise Refused("a band carries no energy")
    return [power / total for power in powers]


def band_lines(reference_shares, core_shares):
    lines = []
    deltas = []
    for index, (low, high) in enumerate(BANDS):
        reference_share = reference_shares[index]
        core_share = core_shares[index]
        if reference_share == 0.0 or core_share == 0.0:
            raise Refused("a band carries no energy")
        delta = 10.0 * math.log10(core_share / reference_share)
        deltas.append(delta)
        passed = abs(delta) <= BAND_TOLERANCE_DB
        lines.append(
            f"band {low}-{high} reference_share={reference_share:.6f}"
            f" core_share={core_share:.6f} delta_db={delta:+.2f}"
            f" tolerance_db={BAND_TOLERANCE_DB}"
            f" band={'pass' if passed else 'fail'}")
    return lines, deltas


def sides_of(mask):
    if mask == 0xC0:
        return "both"
    if mask == 0x40:
        return "left"
    if mask == 0x80:
        return "right"
    return "neither"


def parse_pan(path):
    data = bounded_read(path)
    try:
        text = data.decode("ascii")
    except UnicodeDecodeError:
        raise Refused("sound.txt holds a malformed pan write") from None
    lines = text.splitlines()
    if len(lines) > SOUND_LINE_LIMIT:
        raise Refused("sound.txt holds too many lines")
    writes = []
    for line in lines:
        tokens = line.split()
        if not tokens or tokens[0] != "S":
            continue
        if len(tokens) < 2:
            raise Refused("sound.txt holds a malformed pan write")
        try:
            frame = int(tokens[1], 10)
        except ValueError:
            raise Refused("sound.txt holds a malformed pan write") from None
        if frame < 1:
            raise Refused("sound.txt holds a malformed pan write")
        register = None
        for token in tokens[2:]:
            if token.startswith("ymreg="):
                try:
                    register = int(token[len("ymreg="):], 16)
                except ValueError:
                    raise Refused("sound.txt holds a malformed pan write") from None
            elif token.startswith("ymdata="):
                try:
                    value = int(token[len("ymdata="):], 16)
                except ValueError:
                    raise Refused("sound.txt holds a malformed pan write") from None
                if register is not None:
                    if register == 0x20:
                        writes.append((frame, value))
                    register = None
    return writes


def pan_lines(writes, reference_samples, core_samples, compared):
    one_sided = 0
    windows = []
    for frame, value in writes:
        mask = value & 0xC0
        if mask != 0xC0:
            one_sided += 1
        start = max(0, (frame - 1) * FRAME_CYCLES * SAMPLE_RATE // CLOCK_HZ)
        end = min(compared, frame * FRAME_CYCLES * SAMPLE_RATE // CLOCK_HZ)
        core_peak = 0
        differing = 0
        reference_peak = 0
        for index in range(start, end):
            left = core_samples[2 * index]
            right = core_samples[2 * index + 1]
            if left != right:
                differing += 1
            magnitude = -left if left < 0 else left
            if magnitude > core_peak:
                core_peak = magnitude
            magnitude = -right if right < 0 else right
            if magnitude > core_peak:
                core_peak = magnitude
            magnitude = -reference_samples[index] if reference_samples[index] < 0 \
                else reference_samples[index]
            if magnitude > reference_peak:
                reference_peak = magnitude
        windows.append(
            f"pan frame={frame} mask=0x{mask:02x} sides={sides_of(mask)}"
            f" core_peak={core_peak} reference_peak={reference_peak}"
            f" core_lr_differing={differing}")
    return [f"pan windows={len(writes)} one_sided={one_sided}"] + windows


def compare(reference_a, reference_b, core_a, core_b, sound):
    if same_file(reference_a, reference_b) or same_file(core_a, core_b):
        raise Refused("a determinism pair names the same file")

    reference_digest_a, reference_a_samples = read_reference(reference_a)
    reference_digest_b, reference_b_samples = read_reference(reference_b)
    core_digest_a, core_a_samples = read_core(core_a)
    core_digest_b, core_b_samples = read_core(core_b)

    for samples in (reference_a_samples, reference_b_samples):
        if not any(samples):
            raise Refused("a capture is silent")
    for samples in (core_a_samples, core_b_samples):
        if not any(samples):
            raise Refused("a capture is silent")

    if reference_digest_a != reference_digest_b:
        raise Refused("the reference captures differ between runs")
    if core_digest_a != core_digest_b:
        raise Refused("the core captures differ between runs")

    reference_total = len(reference_a_samples)
    core_total = len(core_a_samples) // 2
    difference = core_total - reference_total
    if abs(difference) > LENGTH_TOLERANCE:
        raise Refused("the captures differ in length beyond one frame")

    pan_writes = parse_pan(sound)

    compared = min(reference_total, core_total)
    reference_peak, reference_energy = reference_level(reference_a_samples,
                                                       compared)
    reference_rms = math.sqrt(reference_energy / compared)
    core_peak, core_energy, lr_differing = core_level(core_a_samples, compared)
    core_rms = math.sqrt(core_energy / (2 * compared))

    # The whole-file silence check above does not cover the common prefix: the
    # longer capture can be silent over [0, compared) while carrying audio
    # later. dbfs(0) is undefined, so refuse before the level lines.
    if reference_peak == 0 or core_peak == 0:
        raise Refused("a capture is silent")

    reference_peak_db = dbfs(reference_peak)
    reference_rms_db = dbfs(reference_rms)
    core_peak_db = dbfs(core_peak)
    core_rms_db = dbfs(core_rms)
    peak_delta = core_peak_db - reference_peak_db
    rms_delta = core_rms_db - reference_rms_db
    level_pass = (abs(peak_delta) <= PEAK_TOLERANCE_DB
                  and abs(rms_delta) <= RMS_TOLERANCE_DB)

    reference_shares = band_shares(reference_a_samples, compared, 1)
    core_shares = band_shares(core_a_samples, compared, 2)
    bands, band_deltas = band_lines(reference_shares, core_shares)
    band_pass = all(abs(delta) <= BAND_TOLERANCE_DB for delta in band_deltas)
    pans = pan_lines(pan_writes, reference_a_samples, core_a_samples, compared)
    mono = ("mono core=by-construction reference=mono" if lr_differing == 0
            else "mono core=not-mono reference=mono")

    record = [
        "determinism reference=identical core=identical",
        f"reference channels=1 rate={SAMPLE_RATE} samples={reference_total}",
        f"core channels=2 rate={SAMPLE_RATE} samples={core_total}"
        f" lr_differing={lr_differing}",
        f"align compared={compared} reference_samples={reference_total}"
        f" core_samples={core_total} difference={difference:+d}"
        f" bound={LENGTH_TOLERANCE}",
        f"level reference_peak={reference_peak}"
        f" reference_peak_dbfs={reference_peak_db:.2f}"
        f" reference_rms={reference_rms:.2f}"
        f" reference_rms_dbfs={reference_rms_db:.2f}",
        f"level core_peak={core_peak} core_peak_dbfs={core_peak_db:.2f}"
        f" core_rms={core_rms:.2f} core_rms_dbfs={core_rms_db:.2f}",
        f"delta peak_db={peak_delta:+.2f} tolerance_db={PEAK_TOLERANCE_DB}"
        f" peak={'pass' if abs(peak_delta) <= PEAK_TOLERANCE_DB else 'fail'}",
        f"delta rms_db={rms_delta:+.2f} tolerance_db={RMS_TOLERANCE_DB}"
        f" rms={'pass' if abs(rms_delta) <= RMS_TOLERANCE_DB else 'fail'}",
    ]
    record.extend(bands)
    record.extend(pans)
    record.append(mono)
    record.append(f"verdict level={'pass' if level_pass else 'fail'}"
                  f" band={'pass' if band_pass else 'fail'}")
    return record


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


def interleave(values):
    result = []
    for value in values:
        result.append(value)
        result.append(value)
    return result


def build_fixtures(directory):
    tone = [int(round(8000 * math.sin(2.0 * math.pi * 440.0 * index
                                      / SAMPLE_RATE)))
            for index in range(SAMPLE_RATE // 2)]
    tone_1k = [int(round(8000 * math.sin(2.0 * math.pi * 1000.0 * index
                                       / SAMPLE_RATE)))
               for index in range(SAMPLE_RATE // 2)]
    tone_4k = [int(round(8000 * math.sin(2.0 * math.pi * 4000.0 * index
                                       / SAMPLE_RATE)))
               for index in range(SAMPLE_RATE // 2)]
    silence = [0] * len(tone)
    stereo = interleave(tone)
    tone_stereo = interleave(tone_1k)
    shift_stereo = interleave(tone_4k)
    gain = 10.0 ** (3.0 / 20.0)
    louder = [int(round(value * gain)) for value in stereo]
    tone_louder = [int(round(value * gain)) for value in tone_stereo]
    differs = []
    for value in tone:
        differs.append(value)
        differs.append(value + 1)
    long_core = stereo + [0, 0] * 806
    # The reference is silent over the whole common prefix but carries audio
    # past the shorter core's end, so the prefix peak is zero while neither
    # capture is silent on its own.
    prefix_silent = [0] * len(tone) + tone[:800]

    paths = {
        "reference_a": os.path.join(directory, "reference-a.wav"),
        "reference_b": os.path.join(directory, "reference-b.wav"),
        "silent_a": os.path.join(directory, "silent-a.wav"),
        "silent_b": os.path.join(directory, "silent-b.wav"),
        "core_a": os.path.join(directory, "core-a.pcm"),
        "core_b": os.path.join(directory, "core-b.pcm"),
        "core_gain_a": os.path.join(directory, "core-gain-a.pcm"),
        "core_gain_b": os.path.join(directory, "core-gain-b.pcm"),
        "reference_tone_a": os.path.join(directory, "reference-tone-a.wav"),
        "reference_tone_b": os.path.join(directory, "reference-tone-b.wav"),
        "core_tone_a": os.path.join(directory, "core-tone-a.pcm"),
        "core_tone_b": os.path.join(directory, "core-tone-b.pcm"),
        "core_tone_gain_a": os.path.join(directory, "core-tone-gain-a.pcm"),
        "core_tone_gain_b": os.path.join(directory, "core-tone-gain-b.pcm"),
        "core_tone_shift_a": os.path.join(directory, "core-tone-shift-a.pcm"),
        "core_tone_shift_b": os.path.join(directory, "core-tone-shift-b.pcm"),
        "core_differs_a": os.path.join(directory, "core-differs-a.pcm"),
        "core_differs_b": os.path.join(directory, "core-differs-b.pcm"),
        "core_long_a": os.path.join(directory, "core-long-a.pcm"),
        "core_long_b": os.path.join(directory, "core-long-b.pcm"),
        "reference_rate_a": os.path.join(directory, "reference-rate-a.wav"),
        "reference_rate_b": os.path.join(directory, "reference-rate-b.wav"),
        "reference_stereo_a": os.path.join(directory,
                                           "reference-stereo-a.wav"),
        "reference_stereo_b": os.path.join(directory,
                                           "reference-stereo-b.wav"),
        "reference_prefix_a": os.path.join(directory,
                                           "reference-prefix-a.wav"),
        "reference_prefix_b": os.path.join(directory,
                                           "reference-prefix-b.wav"),
        "sound": os.path.join(directory, "sound.txt"),
        "sound_pan": os.path.join(directory, "sound-pan.txt"),
        "oversized": os.path.join(directory, "oversized.bin"),
    }
    write_wav(paths["reference_a"], tone)
    write_wav(paths["reference_b"], tone)
    write_wav(paths["silent_a"], silence)
    write_wav(paths["silent_b"], silence)
    write_core(paths["core_a"], stereo)
    write_core(paths["core_b"], stereo)
    write_core(paths["core_gain_a"], louder)
    write_core(paths["core_gain_b"], louder)
    write_wav(paths["reference_tone_a"], tone_1k)
    write_wav(paths["reference_tone_b"], tone_1k)
    write_core(paths["core_tone_a"], tone_stereo)
    write_core(paths["core_tone_b"], tone_stereo)
    write_core(paths["core_tone_gain_a"], tone_louder)
    write_core(paths["core_tone_gain_b"], tone_louder)
    write_core(paths["core_tone_shift_a"], shift_stereo)
    write_core(paths["core_tone_shift_b"], shift_stereo)
    write_core(paths["core_differs_a"], differs)
    write_core(paths["core_differs_b"], differs)
    write_core(paths["core_long_a"], long_core)
    write_core(paths["core_long_b"], long_core)
    write_wav(paths["reference_rate_a"], tone, rate=44100)
    write_wav(paths["reference_rate_b"], tone, rate=44100)
    write_wav(paths["reference_stereo_a"], stereo, channels=2)
    write_wav(paths["reference_stereo_b"], stereo, channels=2)
    write_wav(paths["reference_prefix_a"], prefix_silent)
    write_wav(paths["reference_prefix_b"], prefix_silent)
    with open(paths["sound"], "w", encoding="ascii") as stream:
        stream.write("S 1 pc=000000 irq=0 ymreg=20 ymdata=e0\n")
    with open(paths["sound_pan"], "w", encoding="ascii") as stream:
        stream.write("S 1 ymreg=20 ymdata=e0\n")
        stream.write("S 2 ymreg=20 ymdata=40\n")
    with open(paths["oversized"], "wb") as stream:
        stream.truncate(FILE_LIMIT + 1)
    return paths


def control_determinism(paths):
    lines = compare(paths["reference_a"], paths["reference_b"],
                    paths["core_a"], paths["core_b"], paths["sound"])
    if lines[0] != "determinism reference=identical core=identical":
        raise AssertionError("the determinism line was not identical")
    if not any(line.startswith("align compared=") for line in lines):
        raise AssertionError("the align line was absent")


def control_determinism_refused(paths):
    with open(paths["reference_b"], "rb") as stream:
        data = bytearray(stream.read())
    offset = data.find(b"data")
    if offset < 0:
        raise AssertionError("the fixture has no data chunk")
    data[offset + 8] ^= 0x01
    perturbed = os.path.join(os.path.dirname(paths["reference_a"]),
                             "reference-c.wav")
    with open(perturbed, "wb") as stream:
        stream.write(data)
    try:
        compare(paths["reference_a"], perturbed, paths["core_a"],
                paths["core_b"], paths["sound"])
    except Refused as error:
        if str(error) != "the reference captures differ between runs":
            raise AssertionError("a perturbed reference took the wrong"
                                 " refusal") from None
    else:
        raise AssertionError("a perturbed reference was not refused")


def control_silent_refused(paths):
    try:
        compare(paths["silent_a"], paths["silent_b"], paths["core_a"],
                paths["core_b"], paths["sound"])
    except Refused as error:
        if str(error) != "a capture is silent":
            raise AssertionError("a silent capture took the wrong refusal") from None
    else:
        raise AssertionError("a silent capture was not refused")


def control_silent_prefix_refused(paths):
    try:
        compare(paths["reference_prefix_a"], paths["reference_prefix_b"],
                paths["core_a"], paths["core_b"], paths["sound"])
    except Refused as error:
        if str(error) != "a capture is silent":
            raise AssertionError("a silent common prefix took the wrong"
                                 " refusal") from None
    else:
        raise AssertionError("a silent common prefix was not refused")


def control_level_gain(paths):
    lines = compare(paths["reference_a"], paths["reference_b"],
                    paths["core_gain_a"], paths["core_gain_b"], paths["sound"])
    peak = next(line for line in lines if line.startswith("delta peak_db="))
    rms = next(line for line in lines if line.startswith("delta rms_db="))
    if "peak=fail" not in peak:
        raise AssertionError("a +3 dB peak did not fail the level tolerance")
    if "rms=fail" not in rms:
        raise AssertionError("a +3 dB rms did not fail the level tolerance")
    peak_value = float(peak.split("peak_db=")[1].split()[0])
    rms_value = float(rms.split("rms_db=")[1].split()[0])
    if abs(peak_value - 3.0) > 0.05:
        raise AssertionError("the +3 dB peak delta was not near +3.00")
    if abs(rms_value - 3.0) > 0.05:
        raise AssertionError("the +3 dB rms delta was not near +3.00")


def control_identical_input_refused(paths):
    try:
        compare(paths["reference_a"], paths["reference_a"], paths["core_a"],
                paths["core_b"], paths["sound"])
    except Refused as error:
        if str(error) != "a determinism pair names the same file":
            raise AssertionError("an identical input took the wrong refusal") from None
    else:
        raise AssertionError("an identical input was not refused")


def control_band_tone_placement(paths):
    lines = compare(paths["reference_tone_a"], paths["reference_tone_b"],
                    paths["core_tone_a"], paths["core_tone_b"], paths["sound"])
    band = next(line for line in lines if line.startswith("band 200-2000 "))
    share = float(band.split("reference_share=")[1].split()[0])
    if share <= 0.99:
        raise AssertionError("a 1 kHz tone did not concentrate in 200-2000")


def control_band_flat(paths):
    lines = compare(paths["reference_tone_a"], paths["reference_tone_b"],
                    paths["core_tone_a"], paths["core_tone_b"], paths["sound"])
    bands = [line for line in lines if line.startswith("band ")]
    if len(bands) != 4:
        raise AssertionError("an identical pair did not give four band lines")
    for line in bands:
        delta = float(line.split("delta_db=")[1].split()[0])
        if abs(delta) > 0.005:
            raise AssertionError("an identical pair did not give a 0.00 dB delta")
        if "band=pass" not in line:
            raise AssertionError("an identical pair did not pass a band")
    verdict = next(line for line in lines if line.startswith("verdict "))
    if "band=pass" not in verdict:
        raise AssertionError("the verdict did not pass the band check")


def control_band_tone_shift(paths):
    lines = compare(paths["reference_tone_a"], paths["reference_tone_b"],
                    paths["core_tone_shift_a"], paths["core_tone_shift_b"],
                    paths["sound"])
    failed = {}
    for line in lines:
        if line.startswith("band "):
            failed[line.split()[1]] = "band=fail" in line
    for label in ("200-2000", "2000-8000"):
        if not failed.get(label, False):
            raise AssertionError("a tone shift did not fail the band tolerance")


def control_band_gain_invariance(paths):
    lines = compare(paths["reference_tone_a"], paths["reference_tone_b"],
                    paths["core_tone_gain_a"], paths["core_tone_gain_b"],
                    paths["sound"])
    bands = [line for line in lines if line.startswith("band ")]
    if len(bands) != 4:
        raise AssertionError("a +3 dB core did not give four band lines")
    for line in bands:
        if "band=pass" not in line:
            raise AssertionError("a +3 dB core failed a band tolerance")
    verdict = next(line for line in lines if line.startswith("verdict "))
    if "band=pass" not in verdict:
        raise AssertionError("a +3 dB core failed the band verdict")


def control_lr_difference(paths):
    lines = compare(paths["reference_a"], paths["reference_b"],
                    paths["core_differs_a"], paths["core_differs_b"],
                    paths["sound"])
    core = next(line for line in lines if line.startswith("core channels=2 "))
    differing = int(core.split("lr_differing=")[1].split()[0])
    if differing == 0:
        raise AssertionError("a stereo difference was not counted")
    if "mono core=not-mono reference=mono" not in lines:
        raise AssertionError("a stereo difference did not report not-mono")


def control_pan_mask(paths):
    lines = compare(paths["reference_a"], paths["reference_b"],
                    paths["core_a"], paths["core_b"], paths["sound_pan"])
    if "pan windows=2 one_sided=1" not in lines:
        raise AssertionError("the pan windows were not counted")
    if not any(line.startswith("pan frame=1 mask=0xc0 sides=both ")
               for line in lines):
        raise AssertionError("the both-sides mask was not lower-case 0xc0")
    if not any(line.startswith("pan frame=2 mask=0x40 sides=left ")
               for line in lines):
        raise AssertionError("a left-only mask was not reported")


def control_length_refused(paths):
    try:
        compare(paths["reference_a"], paths["reference_b"],
                paths["core_long_a"], paths["core_long_b"], paths["sound"])
    except Refused as error:
        if str(error) != "the captures differ in length beyond one frame":
            raise AssertionError("a long core took the wrong refusal") from None
    else:
        raise AssertionError("a long core was not refused")


def control_rate_refused(paths):
    try:
        compare(paths["reference_rate_a"], paths["reference_rate_b"],
                paths["core_a"], paths["core_b"], paths["sound"])
    except Refused as error:
        if str(error) != "the reference is not mono 16-bit 48 kHz":
            raise AssertionError("a 44.1 kHz reference took the wrong"
                                 " refusal") from None
    else:
        raise AssertionError("a 44.1 kHz reference was not refused")


def control_mono_reference_refused(paths):
    try:
        compare(paths["reference_stereo_a"], paths["reference_stereo_b"],
                paths["core_a"], paths["core_b"], paths["sound"])
    except Refused as error:
        if str(error) != "the reference is not mono 16-bit 48 kHz":
            raise AssertionError("a two-channel reference took the wrong"
                                 " refusal") from None
    else:
        raise AssertionError("a two-channel reference was not refused")


def control_oversized_refused(paths):
    try:
        compare(paths["oversized"], paths["reference_a"],
                paths["core_a"], paths["core_b"], paths["sound"])
    except Refused as error:
        if str(error) != "an input is too large":
            raise AssertionError("an oversized input took the wrong"
                                 " refusal") from None
    else:
        raise AssertionError("an oversized input was not refused")


def self_test():
    directory = tempfile.mkdtemp(prefix="audio-compare-")
    try:
        paths = build_fixtures(directory)
        controls = (
            ("determinism", control_determinism),
            ("determinism-refused", control_determinism_refused),
            ("silent-refused", control_silent_refused),
            ("silent-prefix-refused", control_silent_prefix_refused),
            ("level-gain", control_level_gain),
            ("identical-input-refused", control_identical_input_refused),
            ("band-tone-placement", control_band_tone_placement),
            ("band-flat", control_band_flat),
            ("band-tone-shift", control_band_tone_shift),
            ("band-gain-invariance", control_band_gain_invariance),
            ("lr-difference", control_lr_difference),
            ("pan-mask", control_pan_mask),
            ("length-refused", control_length_refused),
            ("rate-refused", control_rate_refused),
            ("mono-reference-refused", control_mono_reference_refused),
            ("oversized-refused", control_oversized_refused),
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
                      " a fixture could not be read or written.",
                      file=sys.stderr)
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
    if (len(arguments) == 8 and arguments[0] == "--reference"
            and arguments[3] == "--core" and arguments[6] == "--sound"):
        try:
            for line in compare(arguments[1], arguments[2], arguments[4],
                                arguments[5], arguments[7]):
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
            print("Failed: the comparison could not be completed.",
                  file=sys.stderr)
            return 1
        return 0
    print(USAGE, file=sys.stderr)
    return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
