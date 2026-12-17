#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Write one 384x224 frame as raw RGB, from a PNG or from raw BGRA.

usage: python3 -I tools/png-rgb.py IN.png OUT.rgb
       python3 -I tools/png-rgb.py --bgra IN.bgra OUT.rgb

Only 8-bit, non-interlaced RGB or RGBA is accepted. Anything else is refused.
"""
import struct
import sys
import zlib

WIDTH = 384
HEIGHT = 224
FILE_LIMIT = 1 << 20


class Refused(Exception):
    pass


def chunks(data):
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        raise Refused("not a PNG")
    offset = 8
    while offset + 12 <= len(data):
        length, kind = struct.unpack_from(">I4s", data, offset)
        end = offset + 12 + length
        if end > len(data):
            break
        body = data[offset + 8 : end - 4]
        if zlib.crc32(kind + body) != struct.unpack_from(">I", data, end - 4)[0]:
            raise Refused("bad chunk checksum")
        yield kind, body
        if kind == b"IEND":
            return
        offset = end
    raise Refused("truncated PNG")


def paeth(left, up, corner):
    estimate = left + up - corner
    a, b, c = abs(estimate - left), abs(estimate - up), abs(estimate - corner)
    if a <= b and a <= c:
        return left
    return up if b <= c else corner


def decode(data):
    header = None
    packed = bytearray()
    for kind, body in chunks(data):
        if header is None:
            if kind != b"IHDR" or len(body) != 13:
                raise Refused("header is missing")
            header = struct.unpack(">IIBBBBB", body)
        elif kind == b"IDAT":
            packed += body
    width, height, depth, colour, compression, method, interlace = header
    if (width, height) != (WIDTH, HEIGHT):
        raise Refused("size is not 384x224")
    if depth != 8 or colour not in (2, 6) or compression or method or interlace:
        raise Refused("format is not 8-bit non-interlaced RGB or RGBA")
    step = 3 if colour == 2 else 4
    stride = WIDTH * step
    expected = HEIGHT * (stride + 1)
    inflate = zlib.decompressobj()
    raw = inflate.decompress(bytes(packed), expected + 1)
    if len(raw) != expected or not inflate.eof:
        raise Refused("pixel data has the wrong length")
    previous = bytearray(stride)
    output = bytearray()
    for y in range(HEIGHT):
        start = y * (stride + 1)
        kind = raw[start]
        row = bytearray(raw[start + 1 : start + 1 + stride])
        if kind > 4:
            raise Refused("unknown row filter")
        for x in range(stride):
            left = row[x - step] if x >= step else 0
            corner = previous[x - step] if x >= step else 0
            up = previous[x]
            predicted = (0, left, up, (left + up) // 2, paeth(left, up, corner))[kind]
            row[x] = (row[x] + predicted) & 0xFF
        for x in range(0, stride, step):
            output += row[x : x + 3]
        previous = row
    return bytes(output)


def from_bgra(data):
    if len(data) != WIDTH * HEIGHT * 4:
        raise Refused("BGRA frame has the wrong length")
    output = bytearray(WIDTH * HEIGHT * 3)
    for channel in range(3):
        output[channel::3] = data[2 - channel :: 4]
    return bytes(output)


def main(arguments):
    convert = decode
    if arguments[:1] == ["--bgra"]:
        convert = from_bgra
        arguments = arguments[1:]
    if len(arguments) != 2:
        print("usage: png-rgb.py [--bgra] IN OUT", file=sys.stderr)
        return 2
    try:
        with open(arguments[0], "rb") as stream:
            data = stream.read(FILE_LIMIT + 1)
        if len(data) > FILE_LIMIT:
            raise Refused("input is too large")
        pixels = convert(data)
        with open(arguments[1], "wb") as stream:
            stream.write(pixels)
    except (Refused, zlib.error) as error:
        print(f"Refused: {error}.", file=sys.stderr)
        return 1
    except OSError:
        print("Refused: a file could not be read or written.", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
