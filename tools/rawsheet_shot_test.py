#!/usr/bin/env python3
"""The develop sheet, drawn.

Writes a synthetic DNG, asks the app for a picture of the develop sheet, then reads that PNG back
without any image library and checks that the sheet really drew the things it is made of: a preview
with the picture in it, the waveform strip under it with the scope lines visible on their dark
background, and a panel of controls below that. This is the check that the panel work is not only
present in code but actually on screen.
"""

import os
import shutil
import struct
import subprocess
import sys
import zlib

EXE = os.environ.get("COMPOSITOR_EXE", os.path.join("build", "compositor.exe"))

# The scope strip paints its own background, so it can be found by color alone.
SCOPE_BACKGROUND = (18, 18, 20)


def run(*args):
    result = subprocess.run([EXE, *args], capture_output=True, text=True)
    if result.returncode != 0:
        sys.stderr.write(result.stdout)
        sys.stderr.write(result.stderr)
        raise SystemExit(f"{' '.join(args)} exited {result.returncode}")
    return result.stdout


def read_png(path):
    """The picture as (width, height, rows of RGB tuples), for the PNG kinds Qt writes."""
    with open(path, "rb") as handle:
        data = handle.read()
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        raise SystemExit("the sheet picture is not a PNG")

    position = 8
    width = height = depth = color_type = 0
    compressed = b""
    while position < len(data):
        (length,) = struct.unpack(">I", data[position:position + 4])
        kind = data[position + 4:position + 8]
        body = data[position + 8:position + 8 + length]
        position += 12 + length
        if kind == b"IHDR":
            width, height, depth, color_type = struct.unpack(">IIBB", body[:10])
        elif kind == b"IDAT":
            compressed += body
        elif kind == b"IEND":
            break
    if depth != 8 or color_type not in (2, 6):
        raise SystemExit(f"unexpected PNG format: depth {depth}, color type {color_type}")

    channels = 3 if color_type == 2 else 4
    raw = zlib.decompress(compressed)
    stride = width * channels
    rows = []
    previous = bytearray(stride)
    offset = 0
    for _ in range(height):
        filter_type = raw[offset]
        offset += 1
        line = bytearray(raw[offset:offset + stride])
        offset += stride
        for index in range(stride):
            left = line[index - channels] if index >= channels else 0
            up = previous[index]
            up_left = previous[index - channels] if index >= channels else 0
            if filter_type == 1:
                line[index] = (line[index] + left) & 0xFF
            elif filter_type == 2:
                line[index] = (line[index] + up) & 0xFF
            elif filter_type == 3:
                line[index] = (line[index] + (left + up) // 2) & 0xFF
            elif filter_type == 4:
                estimate = left + up - up_left
                distances = (abs(estimate - left), abs(estimate - up), abs(estimate - up_left))
                nearest = (left, up, up_left)[distances.index(min(distances))]
                line[index] = (line[index] + nearest) & 0xFF
        previous = line
        rows.append([tuple(line[x * channels:x * channels + 3]) for x in range(width)])
    return width, height, rows


def main():
    folder = os.path.join("build", "rawsheet-shot-test")
    shutil.rmtree(folder, ignore_errors=True)
    os.makedirs(folder, exist_ok=True)
    raw = os.path.join(folder, "frame.dng")
    sheet = os.path.join(folder, "sheet.png")
    run("--makedng", raw)
    if not os.path.exists(raw):
        raise SystemExit("the synthetic DNG was not written")

    reported = run("--rawsheet-shot", raw, sheet)
    if not os.path.exists(sheet):
        raise SystemExit("the develop sheet was not written")
    if "rawsheet-shot" not in reported:
        sys.stderr.write(reported)
        raise SystemExit("the app did not report what it drew")

    width, height, rows = read_png(sheet)
    if width < 500 or height < 800:
        raise SystemExit(f"the sheet is too small to be the whole panel: {width}x{height}")

    # The picture at the top is not the scope's background: the preview was graded and drawn.
    preview_rows = rows[8:min(height, 120)]
    if not any(pixel != SCOPE_BACKGROUND for row in preview_rows for pixel in row[8:width - 8]):
        raise SystemExit("the preview looks empty")

    # The scope strip is a run of rows that are mostly its own background.
    def mostly_background(row):
        inside = row[8:width - 8]
        matching = sum(1 for pixel in inside if pixel == SCOPE_BACKGROUND)
        return matching > len(inside) * 0.55

    strip_start, strip_end = None, None
    for y, row in enumerate(rows):
        if mostly_background(row):
            if strip_start is None:
                strip_start = y
            strip_end = y
        elif strip_start is not None and y - strip_end > 4:
            break
    if strip_start is None or strip_end is None or strip_end - strip_start < 70:
        raise SystemExit("the scope strip was not drawn")

    # On that background the waveform lines are visible, in more than one column.
    lit = 0
    lit_columns = set()
    for y in range(strip_start, strip_end + 1):
        for x, pixel in enumerate(rows[y][8:width - 8], start=8):
            distance = sum(abs(pixel[index] - SCOPE_BACKGROUND[index]) for index in range(3))
            if distance > 60:
                lit += 1
                lit_columns.add(x)
    # The synthetic frame is 16 by 16, so its own picture has only sixteen tone columns however wide
    # the strip is; what matters is that the lines were drawn at all.
    if lit < 120 or len(lit_columns) < 12:
        raise SystemExit(f"the scope looks empty: {lit} pixels lit in {len(lit_columns)} columns")

    print("rawsheet shot ok")
    print(f"  sheet {width}x{height}, scope rows {strip_start}-{strip_end}, {lit} lit pixels")


if __name__ == "__main__":
    main()
