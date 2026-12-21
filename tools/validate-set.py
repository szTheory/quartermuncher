#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Validate a loose CPS-1 set directory against a four-column manifest.

The manifest rows are ``name size crc32 sha1``; sizes are hexadecimal and the
digests are the MAME values. The validator reads owner files in place and
writes nothing. Every refusal names a stable case and never a host path.
"""

import hashlib
import os
import re
import shutil
import stat
import sys
import tempfile
import zlib

NAME_RE = re.compile(r"^[A-Za-z0-9._-]+$")
SIZE_RE = re.compile(r"^(?:0[xX])?[0-9a-fA-F]+$")
CRC_RE = re.compile(r"^[0-9a-fA-F]{8}$")
SHA_RE = re.compile(r"^[0-9a-fA-F]{40}$")
MAX_LINE = 256
MAX_MEMBERS = 64
MAX_TOTAL = 0x1000000


class Refusal(Exception):
    """A named validation refusal."""

    def __init__(self, case):
        super().__init__(case)
        self.case = case


def valid_name(name):
    """A member name is a flat printable token with no path syntax."""
    return bool(name) and NAME_RE.match(name) is not None and ".." not in name


def parse_manifest(path):
    """Return (entries, total) or raise Refusal."""
    try:
        with open(path, "rb") as stream:
            raw = stream.read()
    except OSError:
        raise Refusal("set-missing")
    try:
        text = raw.decode("utf-8")
    except UnicodeDecodeError:
        raise Refusal("set-malformed")

    entries = []
    names = set()
    total = 0
    for line in text.splitlines():
        if len(line) > MAX_LINE:
            raise Refusal("set-cap")
        stripped = line.strip()
        if not stripped or stripped.startswith("#"):
            continue
        fields = stripped.split()
        if len(fields) != 4:
            raise Refusal("set-malformed")
        name, size_text, crc_text, sha_text = fields
        if not valid_name(name):
            raise Refusal("set-name")
        if not SIZE_RE.match(size_text):
            raise Refusal("set-malformed")
        if not CRC_RE.match(crc_text) or not SHA_RE.match(sha_text):
            raise Refusal("set-malformed")
        if name in names:
            raise Refusal("set-duplicate")
        size = int(size_text, 16)
        names.add(name)
        entries.append({
            "name": name,
            "size": size,
            "crc32": int(crc_text, 16),
            "sha1": sha_text.lower(),
        })
        total += size
        if len(entries) > MAX_MEMBERS or total > MAX_TOTAL:
            raise Refusal("set-cap")
    if not entries:
        raise Refusal("set-malformed")
    return entries, total


def resolve_directory(path):
    """Require a directory that is not a symlink at its last component."""
    try:
        info = os.lstat(path)
    except OSError:
        raise Refusal("set-missing")
    if stat.S_ISLNK(info.st_mode):
        raise Refusal("set-symlink")
    if not stat.S_ISDIR(info.st_mode):
        raise Refusal("set-missing")


def resolve_manifest(path):
    """Require a regular manifest that is not a symlink at its last component."""
    try:
        info = os.lstat(path)
    except OSError:
        raise Refusal("set-missing")
    if stat.S_ISLNK(info.st_mode):
        raise Refusal("set-symlink")
    if not stat.S_ISREG(info.st_mode):
        raise Refusal("set-missing")


def validate_set(directory, manifest):
    """Return (entries, total) for a valid set or raise Refusal."""
    resolve_directory(directory)
    resolve_manifest(manifest)
    entries, total = parse_manifest(manifest)

    declared = set()
    for entry in entries:
        declared.add(entry["name"])
        path = os.path.join(directory, entry["name"])
        try:
            info = os.lstat(path)
        except OSError:
            raise Refusal("set-missing")
        if stat.S_ISLNK(info.st_mode):
            raise Refusal("set-symlink")
        if not stat.S_ISREG(info.st_mode):
            raise Refusal("set-missing")
        if info.st_size != entry["size"]:
            raise Refusal("set-size")
        try:
            with open(path, "rb") as stream:
                data = stream.read()
        except OSError:
            raise Refusal("set-missing")
        if len(data) != entry["size"]:
            raise Refusal("set-size")
        if (zlib.crc32(data) & 0xFFFFFFFF) != entry["crc32"]:
            raise Refusal("set-digest")
        if hashlib.sha1(data).hexdigest() != entry["sha1"]:
            raise Refusal("set-digest")

    for name in os.listdir(directory):
        if name in declared:
            continue
        try:
            info = os.lstat(os.path.join(directory, name))
        except OSError:
            continue
        if stat.S_ISREG(info.st_mode):
            raise Refusal("set-extra")
    return entries, total


def emit_paths(entries, directory):
    """Return ``name<TAB>path`` lines in manifest order."""
    return [entry["name"] + "\t" + os.path.join(directory, entry["name"])
            for entry in entries]


def authored_bytes(index, size):
    """A deterministic, distinct byte pattern for one authored member."""
    data = bytearray(size)
    for offset in range(size):
        data[offset] = (index + offset) & 0xFF
    return bytes(data)


def write_authored_set(directory, manifest, count):
    """Write COUNT authored members and a matching manifest. No media needed."""
    if count < 1 or count > MAX_MEMBERS:
        raise ValueError("count out of range")
    os.makedirs(directory, exist_ok=True)
    lines = [
        "# SPDX-License-Identifier: Apache-2.0",
        "# Authored set for the validate-set self-test.",
    ]
    total = 0
    for index in range(count):
        name = "authored-%02d.bin" % index
        size = 0x1000 + index * 0x100
        data = authored_bytes(index, size)
        total += size
        if total > MAX_TOTAL:
            raise ValueError("authored set exceeds the total cap")
        with open(os.path.join(directory, name), "wb") as stream:
            stream.write(data)
        lines.append("%s 0x%x %08x %s" % (
            name, size, zlib.crc32(data) & 0xFFFFFFFF,
            hashlib.sha1(data).hexdigest()))
    with open(manifest, "w", encoding="utf-8", newline="\n") as stream:
        stream.write("\n".join(lines) + "\n")


def write_text(path, text):
    with open(path, "w", encoding="utf-8", newline="\n") as stream:
        stream.write(text)


def read_authored_member(directory, name):
    with open(os.path.join(directory, name), "rb") as stream:
        return stream.read()


def expect_pass(directory, manifest):
    entries, total = validate_set(directory, manifest)
    stem = os.path.basename(manifest)
    if stem.endswith(".txt"):
        stem = stem[:-4]
    print("validated set=%s members=%d bytes=0x%x" % (stem, len(entries), total))
    return entries


def expect_case(case, directory, manifest):
    try:
        validate_set(directory, manifest)
    except Refusal as refusal:
        if refusal.case != case:
            raise SystemExit("validate-set expected %s but observed %s" % (case, refusal.case))
        print("refused " + case)
        return
    raise SystemExit("validate-set accepted " + case)


def self_test():
    work = tempfile.mkdtemp(prefix="quartermuncher-validate.")
    try:
        # Positive control: an authored set validates and emits ordered paths.
        base = os.path.join(work, "set")
        manifest = os.path.join(work, "set.txt")
        write_authored_set(base, manifest, 3)
        entries = expect_pass(base, manifest)
        paths = emit_paths(entries, base)
        if len(paths) != 3 or not all(
                line.startswith(entries[index]["name"] + "\t")
                for index, line in enumerate(paths)):
            raise SystemExit("validate-set emitted paths out of order")
        print("validate-set paths passed")

        # Missing member.
        missing = os.path.join(work, "missing")
        missing_manifest = os.path.join(work, "missing.txt")
        write_authored_set(missing, missing_manifest, 2)
        os.remove(os.path.join(missing, "authored-00.bin"))
        expect_case("set-missing", missing, missing_manifest)

        # Extra regular file.
        extra = os.path.join(work, "extra")
        extra_manifest = os.path.join(work, "extra.txt")
        write_authored_set(extra, extra_manifest, 2)
        write_text(os.path.join(extra, "extra.bin"), "x")
        expect_case("set-extra", extra, extra_manifest)

        # Wrong size.
        sized = os.path.join(work, "sized")
        sized_manifest = os.path.join(work, "sized.txt")
        write_authored_set(sized, sized_manifest, 2)
        with open(os.path.join(sized, "authored-00.bin"), "ab") as stream:
            stream.write(b"x")
        expect_case("set-size", sized, sized_manifest)

        # Wrong bytes (both digests differ).
        digest = os.path.join(work, "digest")
        digest_manifest = os.path.join(work, "digest.txt")
        write_authored_set(digest, digest_manifest, 2)
        target = os.path.join(digest, "authored-00.bin")
        with open(target, "r+b") as stream:
            first = stream.read(1)
            stream.seek(0)
            stream.write(bytes([first[0] ^ 0xFF]))
        expect_case("set-digest", digest, digest_manifest)

        # Wrong CRC32 only and wrong SHA1 only, from a valid one-member set.
        one = os.path.join(work, "one")
        one_manifest = os.path.join(work, "one.txt")
        write_authored_set(one, one_manifest, 1)
        data = read_authored_member(one, "authored-00.bin")
        crc = zlib.crc32(data) & 0xFFFFFFFF
        sha = hashlib.sha1(data).hexdigest()
        size = len(data)
        wrong_crc = os.path.join(work, "wrong-crc.txt")
        write_text(wrong_crc, "authored-00.bin 0x%x %08x %s\n" % (size, crc ^ 1, sha))
        expect_case("set-digest", one, wrong_crc)
        wrong_sha = os.path.join(work, "wrong-sha.txt")
        write_text(wrong_sha, "authored-00.bin 0x%x %08x %s\n" % (size, crc, "0" * 40))
        expect_case("set-digest", one, wrong_sha)

        # Duplicate member name.
        duplicate = os.path.join(work, "duplicate.txt")
        write_text(duplicate,
                   "authored-00.bin 0x1000 00000000 %s\n" % ("0" * 40) +
                   "authored-00.bin 0x1000 00000000 %s\n" % ("0" * 40))
        expect_case("set-duplicate", one, duplicate)

        # Three-field line.
        three_fields = os.path.join(work, "three.txt")
        write_text(three_fields, "authored-00.bin 0x1000 00000000\n")
        expect_case("set-malformed", one, three_fields)

        # Bad hex field.
        bad_hex = os.path.join(work, "bad-hex.txt")
        write_text(bad_hex, "authored-00.bin 0xZZ 00000000 %s\n" % ("0" * 40))
        expect_case("set-malformed", one, bad_hex)

        # Name containing ../.
        traversal = os.path.join(work, "traversal.txt")
        write_text(traversal, "../evil 0x1000 00000000 %s\n" % ("0" * 40))
        expect_case("set-name", one, traversal)

        # Empty name: the same predicate the parser uses rejects it.
        if valid_name(""):
            raise SystemExit("validate-set accepted an empty member name")
        print("refused set-name")

        # Symlink member.
        linked = os.path.join(work, "linked")
        linked_manifest = os.path.join(work, "linked.txt")
        write_authored_set(linked, linked_manifest, 2)
        os.remove(os.path.join(linked, "authored-00.bin"))
        os.symlink("authored-01.bin", os.path.join(linked, "authored-00.bin"))
        expect_case("set-symlink", linked, linked_manifest)

        # Member count over 64 (the count check precedes every file read).
        many = os.path.join(work, "many.txt")
        lines = []
        for index in range(MAX_MEMBERS + 1):
            lines.append("m%02d.bin 0x1000 00000000 %s" % (index, "0" * 40))
        write_text(many, "\n".join(lines) + "\n")
        expect_case("set-cap", one, many)

        # Line over 256 characters.
        long_line = os.path.join(work, "long.txt")
        write_text(long_line, "%s 0x1000 00000000 %s\n" % ("a" * 300, "0" * 40))
        expect_case("set-cap", one, long_line)

        # Total declared bytes over 0x1000000.
        oversized = os.path.join(work, "oversized.txt")
        write_text(oversized, "big.bin 0x1000001 00000000 %s\n" % ("0" * 40))
        expect_case("set-cap", one, oversized)
    finally:
        shutil.rmtree(work, ignore_errors=True)
    print("validate-set self-test passed")
    return 0


def usage():
    print("usage: validate-set.py [--emit-paths] [--self-test] "
          "[--write-authored-set DIR MANIFEST COUNT] DIR MANIFEST",
          file=sys.stderr)
    return 2


def main(argv):
    args = list(argv[1:])
    if "--self-test" in args:
        if len(args) != 1:
            return usage()
        return self_test()
    if "--write-authored-set" in args:
        if len(args) != 4 or args[0] != "--write-authored-set":
            return usage()
        try:
            count = int(args[3], 10)
        except ValueError:
            return usage()
        if count < 1 or count > MAX_MEMBERS:
            return usage()
        write_authored_set(args[1], args[2], count)
        print("wrote authored set members=%d" % count)
        return 0

    emit = False
    if "--emit-paths" in args:
        emit = True
        args.remove("--emit-paths")
    if len(args) != 2:
        return usage()
    directory, manifest = args
    try:
        entries, total = validate_set(directory, manifest)
    except Refusal as refusal:
        print("refused " + refusal.case, file=sys.stderr)
        return 1
    if emit:
        for line in emit_paths(entries, directory):
            print(line)
        return 0
    stem = os.path.basename(manifest)
    if stem.endswith(".txt"):
        stem = stem[:-4]
    print("validated set=%s members=%d bytes=0x%x" % (stem, len(entries), total))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
