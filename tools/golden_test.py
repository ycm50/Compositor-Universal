"""Golden-image regression: render the sample project and compare it with the recorded picture.

    python tools/golden_test.py --record        # (re)write tests/golden/<platform>/Demo.png
    python tools/golden_test.py                 # compare, exit 1 on any difference
    python tools/golden_test.py --baseline F    # compare against F instead of the platform's file

Baselines are kept per platform, under tests/golden/<platform>/, because the font rasterizer and
the shaper differ between Windows, macOS and Linux: a picture recorded on one of them does not
match the other two. The folder name comes from `platform_tag()` (windows-x86_64, macos-arm64,
linux-x86_64, ...), so every run on the same machine looks at the same file and the three CI legs
never overwrite each other's baseline.

The comparison is exact by default: two runs of this build are byte-identical, so any change is a
change to the rendering. `--tolerance N` allows a per-channel difference, which is what comparing
against a *different* platform's baseline needs (Qt, FreeType and HarfBuzz versions show up there).
"""
import argparse
import contextlib
import pathlib
import platform
import shutil
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parent.parent
BUILD = ROOT / "build"
GOLDEN = ROOT / "tests" / "golden"
NAME = "Demo.png"


def platform_tag() -> str:
    """A stable short name for this platform, such as windows-x86_64 or macos-arm64."""
    system = {
        "win32": "windows",
        "cygwin": "windows",
        "darwin": "macos",
    }.get(sys.platform, sys.platform)
    machine = platform.machine().lower()
    architecture = {
        "amd64": "x86_64",
        "x86_64": "x86_64",
        "x64": "x86_64",
        "i386": "x86",
        "i686": "x86",
        "arm64": "arm64",
        "aarch64": "arm64",
    }.get(machine, machine or "unknown")
    return "%s-%s" % (system, architecture)


def baseline_path(name: str = NAME) -> pathlib.Path:
    """This platform's recorded picture, e.g. tests/golden/windows-x86_64/Demo.png."""
    return GOLDEN / platform_tag() / name


def find(binary):
    for candidate in (BUILD / (binary + ".exe"), BUILD / binary):
        if candidate.exists():
            return candidate
    raise SystemExit("build it first: %s not found in %s" % (binary, BUILD))


def render(output: pathlib.Path) -> pathlib.Path:
    """Build the sample project, render it, and leave the PNG at `output`."""
    # A scratch directory inside the build tree: the package save needs to stage a directory
    # beside the project it writes, which some system temp locations do not allow.
    scratch = BUILD / "golden-scratch"
    if scratch.exists():
        shutil.rmtree(scratch, ignore_errors=True)
    scratch.mkdir(parents=True, exist_ok=True)
    with contextlib.nullcontext():
        samples = scratch
        subprocess.run([str(find("make_sample")), str(samples)], check=True)
        rendered = samples / "Demo.png"
        subprocess.run([str(find("compositor")), "--render", str(samples / "Demo.comp"), str(rendered)],
                       check=True)
        output.parent.mkdir(parents=True, exist_ok=True)
        output.write_bytes(rendered.read_bytes())
    return output


def pixels(image_path: pathlib.Path):
    """Size and raw RGBA bytes, which is all the comparison needs."""
    from PIL import Image  # part of the bundled Python runtime
    with Image.open(image_path) as image:
        rgba = image.convert("RGBA")
        return rgba.size, rgba.tobytes()


def compare(baseline: pathlib.Path, actual: pathlib.Path, tolerance: int) -> int:
    first_size, first_data = pixels(baseline)
    second_size, second_data = pixels(actual)
    if first_size != second_size:
        print("size differs: %s vs %s" % (first_size, second_size))
        return 1
    worst = 0
    worst_at = None
    different = 0
    width = first_size[0]
    for offset in range(0, len(first_data), 4):
        for channel in range(4):
            a = first_data[offset + channel]
            b = second_data[offset + channel]
            delta = a - b if a > b else b - a
            if delta > worst:
                worst = delta
                worst_at = ((offset // 4) % width, (offset // 4) // width)
        if first_data[offset:offset + 4] != second_data[offset:offset + 4]:
            different += 1
    if worst > tolerance:
        print("%d pixel(s) differ; worst %d at %s (tolerance %d)" % (different, worst, worst_at, tolerance))
        return 1
    print("identical: %dx%d, worst channel delta %d (tolerance %d)"
          % (first_size[0], first_size[1], worst, tolerance))
    return 0


def compare_bytes(baseline: pathlib.Path, actual: pathlib.Path) -> int:
    """Exact comparison, with no image library needed: the PNGs must match byte for byte."""
    first = baseline.read_bytes()
    second = actual.read_bytes()
    if first == second:
        print("identical: %d bytes" % len(first))
        return 0
    print("differ: %d vs %d bytes" % (len(first), len(second)))
    return 1


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--record", action="store_true", help="write the baseline from this build")
    parser.add_argument("--tolerance", type=int, default=0, help="allowed per-channel difference")
    parser.add_argument("--baseline", type=pathlib.Path, default=None,
                        help="compare against this file instead of the platform's baseline")
    arguments = parser.parse_args()

    baseline = arguments.baseline if arguments.baseline is not None else baseline_path()

    actual = render(BUILD / "golden-render.png")
    if arguments.record:
        baseline.parent.mkdir(parents=True, exist_ok=True)
        baseline.write_bytes(actual.read_bytes())
        print("recorded %s" % baseline)
        return 0
    if not baseline.exists():
        if arguments.baseline is None:
            print("no baseline for %s at %s" % (platform_tag(), baseline))
            print("this platform has no baseline yet: record one on a quiet machine with")
            print("    python tools/golden_test.py --record")
        else:
            print("no baseline at %s" % baseline)
            print("point --baseline at an existing picture, or record this platform's baseline with")
            print("    python tools/golden_test.py --record")
        return 1
    if arguments.tolerance == 0:
        return compare_bytes(baseline, actual)
    return compare(baseline, actual, arguments.tolerance)


if __name__ == "__main__":
    sys.exit(main())
