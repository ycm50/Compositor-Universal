"""Checks that dragging a tab reorders the open documents and keeps the shown one.

    python tools/tabs_test.py

Copies the sample project three times, opens all three as tabs, and drags tabs around:
first to last, middle to front, and the current tab itself. The order must follow the drag, and
the `*` marking the shown document must stay on the same document throughout.
"""
import os
import pathlib
import shutil
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
BUILD = ROOT / "build"
SAMPLE = ROOT / "samples" / "Demo.comp"


def find(binary: str) -> pathlib.Path:
    for candidate in (BUILD / (binary + ".exe"), BUILD / binary):
        if candidate.exists():
            return candidate
    raise SystemExit("build it first: %s not found in %s" % (binary, BUILD))


def run(projects, positions=None):
    command = [str(find("compositor")), "--tabs"] + [str(p) for p in projects]
    if positions:
        command += [str(value) for value in positions]
    out = subprocess.run(command, capture_output=True, text=True,
                         env={**os.environ, "QT_QPA_PLATFORM": "offscreen"})
    before = after = None
    for line in out.stdout.splitlines():
        if line.startswith("before:"):
            before = line[len("before:"):].strip()
        elif line.startswith("after:"):
            after = line[len("after:"):].strip()
    return before, after


def main() -> int:
    if not SAMPLE.exists():
        print("no sample project at %s" % SAMPLE)
        return 1
    scratch = BUILD / "tabs-test"
    shutil.rmtree(scratch, ignore_errors=True)
    scratch.mkdir(parents=True, exist_ok=True)
    projects = []
    for name in ("Alpha", "Beta", "Gamma"):
        target = scratch / (name + ".comp")
        shutil.copytree(SAMPLE, target)
        projects.append(target)

    cases = [
        ("first to last", None, "Beta.comp, Gamma.comp *, Alpha.comp"),
        ("middle to front", (1, 0), "Beta.comp, Alpha.comp, Gamma.comp *"),
        ("the current tab to front", (2, 0), "Gamma.comp *, Alpha.comp, Beta.comp"),
    ]
    failures = 0
    for label, positions, expected in cases:
        before, after = run(projects, positions)
        print("%-26s %s -> %s" % (label + ":", before, after))
        if after != expected:
            print("   expected %s" % expected)
            failures += 1
    if failures:
        print("%d tab case(s) wrong" % failures)
        return 1
    print("tabs: reordering follows the drag, and the shown document stays shown")
    return 0


if __name__ == "__main__":
    sys.exit(main())
