#!/usr/bin/env python3
"""The camera raw develop sheet, headless.

Writes a synthetic DNG, then builds the develop sheet for it and checks what it offers: the frame
is decodable, the controls the camera file allows are the ones shown, the as-shot reading is the
camera's own, and nothing starts edited so Reset starts out unavailable.
"""

import os
import shutil
import subprocess
import sys

EXE = os.environ.get("COMPOSITOR_EXE", os.path.join("build", "compositor.exe"))


def run(*args):
    result = subprocess.run([EXE, *args], capture_output=True, text=True)
    if result.returncode != 0:
        sys.stderr.write(result.stdout)
        sys.stderr.write(result.stderr)
        raise SystemExit(f"{' '.join(args)} exited {result.returncode}")
    return result.stdout


def main():
    # Writing happens beside the build tree rather than in %TEMP%: the sandbox denies writes there.
    folder = os.path.join("build", "rawsheet-test")
    shutil.rmtree(folder, ignore_errors=True)
    os.makedirs(folder, exist_ok=True)
    if True:
        path = os.path.join(folder, "frame.dng")
        run("--makedng", path)
        if not os.path.exists(path):
            raise SystemExit("the synthetic DNG was not written")

        output = run("--rawsheet", path)
        lines = [line.strip() for line in output.splitlines() if line.strip()]

        expected = {
            "rawsheet canDecode 1 bits 16 size 16x16",
            "rawsheet noiseReduction 1 lensCorrection 0 highlightRecovery 1",
            "rawsheet asShotNow 1 sixteen 1",
            "rawsheet buttons reset 0",
        }
        missing = [line for line in expected if line not in lines]
        if missing:
            sys.stderr.write(output)
            raise SystemExit(f"the sheet did not report: {missing}")

        # A neutral file reads as neutral light: the camera's own reading is 6500 K, no tint shift.
        as_shot = [line for line in lines if line.startswith("rawsheet asShot temperature")]
        if not as_shot:
            raise SystemExit("the sheet did not report its as-shot reading")
        parts = as_shot[0].split()
        temperature = float(parts[3])
        tint = float(parts[5])
        if abs(temperature - 6500.0) > 1.0:
            raise SystemExit(f"a neutral file should read 6500 K, got {temperature}")
        if abs(tint) > 0.5:
            raise SystemExit(f"a neutral file should read no tint, got {tint}")

        print("rawsheet ok")


if __name__ == "__main__":
    main()
