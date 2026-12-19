#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Compare a pinned-MAME reference WAV with a core PCM dump.

usage: python3 -I tools/audio-compare.py --reference R1.wav R2.wav \
           --core C1.pcm C2.pcm --sound sound.txt
       python3 -I tools/audio-compare.py --self-test

The reference is mono 16-bit 48 kHz. The core dump is interleaved stereo
s16le at 48 kHz. Both determinism pairs must agree byte for byte before any
measurement is printed. Standard output holds only path-free key=value lines.

Exit status is 0 for a completed comparison even when a tolerance fails, 2
for a refusal, usage error or malformed input, and 1 for an operational
failure such as an unreadable file.
"""
import array
import hashlib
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
        with wave.open(path, "rb") as recording:
            if (recording.getnchannels(), recording.getsampwidth(),
                    recording.getframerate()) != (1, 2, SAMPLE_RATE):
                raise Refused("the reference is not mono 16-bit 48 kHz")
            count = recording.getnframes()
            payload = recording.readframes(count)
    except (wave.Error, EOFError):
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


def compare(reference_a, reference_b, core_a, core_b, sound):
    if same_file(reference_a, reference_b) or same_file(core_a, core_b):
        raise Refused("a determinism pair names the same file")

    reference_digest_a, reference_a_samples = read_reference(reference_a)
    reference_digest_b, reference_b_samples = read_reference(reference_b)
    core_digest_a, core_a_samples = read_core(core_a)
    core_digest_b, core_b_samples = read_core(core_b)
    bounded_read(sound)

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

    compared = min(reference_total, core_total)
    reference_peak, reference_energy = reference_level(reference_a_samples,
                                                       compared)
    reference_rms = math.sqrt(reference_energy / compared)
    core_peak, core_energy, lr_differing = core_level(core_a_samples, compared)
    core_rms = math.sqrt(core_energy / (2 * compared))

    reference_peak_db = dbfs(reference_peak)
    reference_rms_db = dbfs(reference_rms)
    core_peak_db = dbfs(core_peak)
    core_rms_db = dbfs(core_rms)
    peak_delta = core_peak_db - reference_peak_db
    rms_delta = core_rms_db - reference_rms_db

    return [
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


def write_wav(path, samples):
    payload = array.array("h", samples)
    if sys.byteorder == "big":
        payload.byteswap()
    with wave.open(path, "wb") as recording:
        recording.setnchannels(1)
        recording.setsampwidth(2)
        recording.setframerate(SAMPLE_RATE)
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


def build_fixtures(directory):
    tone = [int(round(8000 * math.sin(2.0 * math.pi * 440.0 * index
                                      / SAMPLE_RATE)))
            for index in range(SAMPLE_RATE // 2)]
    silence = [0] * len(tone)
    stereo = []
    for value in tone:
        stereo.append(value)
        stereo.append(value)
    gain = 10.0 ** (3.0 / 20.0)
    louder = [int(round(value * gain)) for value in stereo]

    paths = {
        "reference_a": os.path.join(directory, "reference-a.wav"),
        "reference_b": os.path.join(directory, "reference-b.wav"),
        "silent_a": os.path.join(directory, "silent-a.wav"),
        "silent_b": os.path.join(directory, "silent-b.wav"),
        "core_a": os.path.join(directory, "core-a.pcm"),
        "core_b": os.path.join(directory, "core-b.pcm"),
        "core_gain_a": os.path.join(directory, "core-gain-a.pcm"),
        "core_gain_b": os.path.join(directory, "core-gain-b.pcm"),
        "sound": os.path.join(directory, "sound.txt"),
    }
    write_wav(paths["reference_a"], tone)
    write_wav(paths["reference_b"], tone)
    write_wav(paths["silent_a"], silence)
    write_wav(paths["silent_b"], silence)
    write_core(paths["core_a"], stereo)
    write_core(paths["core_b"], stereo)
    write_core(paths["core_gain_a"], louder)
    write_core(paths["core_gain_b"], louder)
    with open(paths["sound"], "w", encoding="ascii") as stream:
        stream.write("S 1 pc=000000 irq=0 ymreg=20 ymdata=e0\n")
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


def self_test():
    directory = tempfile.mkdtemp(prefix="audio-compare-")
    try:
        paths = build_fixtures(directory)
        controls = (
            ("determinism", control_determinism),
            ("determinism-refused", control_determinism_refused),
            ("silent-refused", control_silent_refused),
            ("level-gain", control_level_gain),
            ("identical-input-refused", control_identical_input_refused),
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
        return self_test()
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
        return 0
    print(USAGE, file=sys.stderr)
    return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
