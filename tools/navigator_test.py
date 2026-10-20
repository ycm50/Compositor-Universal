"""Checks that clicking the navigator thumbnail pans the canvas where it was clicked.

    python tools/navigator_test.py

Opens the sample project three times, clicks the thumbnail at 25%, 50% and 75% across, and reads
back where the canvas is looking. The middle click must land exactly on the document centre, the
outer two must move to either side, and the two must be mirror images of one another (the pan is
clamped by the view size, so symmetry is what proves the mapping, not a fixed pixel).
"""
import os
import pathlib
import re
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
BUILD = ROOT / "build"
SAMPLE = ROOT / "samples" / "Demo.comp"
# The separator is a multiplication sign, whose encoding varies by console, so only the numbers
# are matched.
PATTERN = re.compile(r"centre \(([-\d.]+), ([-\d.]+)\) of (\d+)")


def find(binary: str) -> pathlib.Path:
    for candidate in (BUILD / (binary + ".exe"), BUILD / binary):
        if candidate.exists():
            return candidate
    raise SystemExit("build it first: %s not found in %s" % (binary, BUILD))


def centre(fraction: float):
    out = subprocess.run(
        [str(find("compositor")), "--navigator", str(SAMPLE), str(BUILD / "navigator-test.png"),
         str(fraction)],
        capture_output=True,
        text=True,
        env={**os.environ, "QT_QPA_PLATFORM": "offscreen"},
    )
    for line in out.stdout.splitlines():
        found = PATTERN.search(line)
        if found:
            return float(found.group(1)), float(found.group(2))
    print("no centre line from a %.2f click; output was:\n%s%s" % (fraction, out.stdout, out.stderr))
    return None


def main() -> int:
    if not SAMPLE.exists():
        print("no sample project at %s" % SAMPLE)
        return 1
    middle = centre(0.5)
    low = centre(0.25)
    high = centre(0.75)
    if not all((middle, low, high)):
        return 1

    print("centre at 25%%: (%.1f, %.1f)" % low)
    print("centre at 50%%: (%.1f, %.1f)" % middle)
    print("centre at 75%%: (%.1f, %.1f)" % high)

    if abs(middle[0] - 600.0) > 0.5 or abs(middle[1] - 400.0) > 0.5:
        print("the middle click should centre the 1200 x 800 document")
        return 1
    if not low[0] < middle[0] < high[0]:
        print("clicks left of centre should pan left, right of centre right")
        return 1
    if abs((middle[0] - low[0]) - (high[0] - middle[0])) > 1.0:
        print("the two outer pans are not mirror images: %.1f vs %.1f"
              % (middle[0] - low[0], high[0] - middle[0]))
        return 1
    print("navigator: middle click centres, outer clicks pan symmetrically")
    return 0


if __name__ == "__main__":
    sys.exit(main())
