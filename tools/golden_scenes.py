"""Golden images for the sample scenes: four small projects, one per area, rendered and kept.

    python tools/golden_scenes.py --record     # (re)write tests/golden/<platform>/scenes/*.png
    python tools/golden_scenes.py              # compare, exit 1 on any difference

Exact by default: two runs of this build are byte-identical. `--tolerance N` compares pixels
instead, for checking against a baseline recorded on another platform. The baselines are kept per
platform (`tests/golden/<platform>/scenes/`), named by `golden_test.platform_tag()`.
"""
import argparse
import pathlib
import shutil
import subprocess
import sys

from golden_test import platform_tag

ROOT = pathlib.Path(__file__).resolve().parent.parent
BUILD = ROOT / "build"
GOLDEN = ROOT / "tests" / "golden" / platform_tag() / "scenes"
SCENES = ["BlendModes", "Masks", "Geometry", "Paint", "Adjustments", "Filters"]


def find(binary: str) -> pathlib.Path:
    for candidate in (BUILD / (binary + ".exe"), BUILD / binary):
        if candidate.exists():
            return candidate
    raise SystemExit("build it first: %s not found in %s" % (binary, BUILD))


def render_all() -> pathlib.Path:
    """Generate the scenes under the build tree and return that folder."""
    folder = BUILD / "golden-scenes"
    if folder.exists():
        shutil.rmtree(folder, ignore_errors=True)
    folder.mkdir(parents=True, exist_ok=True)
    subprocess.run([str(find("make_scenes")), str(folder)], check=True)
    return folder


def compare_bytes(name: str, baseline: pathlib.Path, actual: pathlib.Path) -> bool:
    if baseline.read_bytes() == actual.read_bytes():
        return True
    print("%s: differs" % name)
    return False


def compare_pixels(name: str, baseline: pathlib.Path, actual: pathlib.Path, tolerance: int) -> bool:
    from PIL import Image

    with Image.open(baseline) as first_image, Image.open(actual) as second_image:
        first = first_image.convert("RGBA")
        second = second_image.convert("RGBA")
        if first.size != second.size:
            print("%s: size %s vs %s" % (name, first.size, second.size))
            return False
        a = first.tobytes()
        b = second.tobytes()
        worst = 0
        for index in range(0, len(a), 4):
            for channel in range(4):
                delta = abs(a[index + channel] - b[index + channel])
                if delta > worst:
                    worst = delta
        if worst > tolerance:
            print("%s: worst channel delta %d (tolerance %d)" % (name, worst, tolerance))
            return False
        print("%s: identical within %d" % (name, worst))
        return True


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--record", action="store_true")
    parser.add_argument("--tolerance", type=int, default=0)
    arguments = parser.parse_args()

    rendered = render_all()
    if arguments.record:
        GOLDEN.mkdir(parents=True, exist_ok=True)
        for name in SCENES:
            shutil.copyfile(rendered / (name + ".png"), GOLDEN / (name + ".png"))
            print("recorded %s" % name)
        return 0

    failures = 0
    for name in SCENES:
        baseline = GOLDEN / (name + ".png")
        actual = rendered / (name + ".png")
        if not baseline.exists():
            print("%s: no baseline for %s at %s; record one on a quiet machine with "
                  "--record" % (name, platform_tag(), baseline))
            failures += 1
            continue
        if arguments.tolerance == 0:
            ok = compare_bytes(name, baseline, actual)
        else:
            ok = compare_pixels(name, baseline, actual, arguments.tolerance)
        if not ok:
            failures += 1
    if failures:
        print("%d scene(s) differ" % failures)
        return 1
    print("all %d scene(s) match" % len(SCENES))
    return 0


if __name__ == "__main__":
    sys.exit(main())
