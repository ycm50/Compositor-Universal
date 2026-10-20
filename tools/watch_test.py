"""Checks that an open project picks up an edit made from outside.

    python tools/watch_test.py

Copies the sample project, opens it with `--watch`, rewrites the manifest's height the way another
tool would, and expects exactly one reload at the new size. Exits 1 on anything else.
"""
import json
import pathlib
import shutil
import subprocess
import sys
import time

ROOT = pathlib.Path(__file__).resolve().parent.parent
BUILD = ROOT / "build"
SAMPLE = ROOT / "samples" / "Demo.comp"


def find(binary: str) -> pathlib.Path:
    for candidate in (BUILD / (binary + ".exe"), BUILD / binary):
        if candidate.exists():
            return candidate
    raise SystemExit("build it first: %s not found in %s" % (binary, BUILD))


def main() -> int:
    if not SAMPLE.exists():
        print("no sample project at %s" % SAMPLE)
        return 1
    scratch = BUILD / "watch-test"
    shutil.rmtree(scratch, ignore_errors=True)
    scratch.mkdir(parents=True, exist_ok=True)
    project = scratch / "Demo.comp"
    shutil.copytree(SAMPLE, project)

    watcher = subprocess.Popen(
        [str(find("compositor")), "--watch", str(project), "6000"],
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
        env={**__import__("os").environ, "QT_QPA_PLATFORM": "offscreen"},
    )
    time.sleep(1.5)

    # The same edit another tool would make: rewrite the manifest in place.
    manifest = project / "manifest.json"
    document = json.loads(manifest.read_text(encoding="utf-8"))
    document["height"] = int(document["height"]) - 1
    manifest.write_text(json.dumps(document, indent=2), encoding="utf-8")
    expected = document["height"]

    output, _ = watcher.communicate(timeout=30)
    print(output.strip())
    reloads = [line for line in output.splitlines() if line.startswith("reloaded")]
    if len(reloads) != 1:
        print("%d reload(s), expected exactly 1" % len(reloads))
        return 1
    if ("1200x%d" % expected) not in reloads[0]:
        print("reloaded at the wrong size; expected 1200x%d" % expected)
        return 1
    print("hot reload: one reload at 1200x%d" % expected)
    return 0


if __name__ == "__main__":
    sys.exit(main())
