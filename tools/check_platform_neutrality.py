"""Check the sources stay platform-neutral.

`core/` is already guarded by the CMake purity target (no Qt Widgets/QML, no platform ifdefs).
This tool looks at the whole tree for the things that would quietly tie the build to one platform:
platform macros, platform headers, absolute separator assumptions in paths, and shelling out.

Run it before claiming the build is cross-platform:

    python tools/check_platform_neutrality.py
"""
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent


def _generated(part: str) -> bool:
    """Build trees are not sources: a generated moc_predefs.h or CMake compiler probe carries
    platform macros no matter what the sources say, and a checkout can hold more than one of them
    (`build`, `build-agent-*`, `core_tests_output`)."""
    return part.startswith("build") or part == "core_tests_output"


SOURCES = [p for pattern in ("*.cpp", "*.h", "*.c") for p in ROOT.rglob(pattern)
           if not any(_generated(part) for part in p.parts) and "tools" not in p.parts]

# A finding is (pattern, why) — every one of these would break a second platform.
RULES = [
    (re.compile(r"\bQ_OS_[A-Z]+\b"), "Qt platform macro: branch through a portable API instead"),
    (re.compile(r"\b__APPLE__\b|\b__linux__\b|\b_WIN32\b|\b_WIN64\b|\b_MSC_VER\b"),
     "compiler/platform macro"),
    (re.compile(r"#include\s*[<\"](windows|unistd|sys/|mach/|CoreFoundation|AppKit|Metal)"),
     "platform-only header"),
    (re.compile(r"\bQProcess\b|\bsystem\s*\(|\bpopen\s*\("), "shelling out: not portable behaviour"),
    (re.compile(r"\"[A-Za-z]:\\\\"), "hard-coded Windows path"),
    (re.compile(r"\\\\n\"\s*\)"), "uses a backslash separator to join paths"),
]

ALLOWED = {
    # CMake's own plumbing is not compiled into the app.
    "cmake",
}


def main() -> int:
    findings = []
    for path in sorted(SOURCES):
        relative = path.relative_to(ROOT)
        if relative.parts and relative.parts[0] in ALLOWED:
            continue
        for number, line in enumerate(path.read_text(encoding="utf-8", errors="replace").splitlines(), 1):
            stripped = line.strip()
            if stripped.startswith("//") or stripped.startswith("*"):
                continue  # prose in a comment may mention a platform
            for pattern, why in RULES:
                if pattern.search(line):
                    findings.append((relative, number, stripped[:110], why))
                    break

    if findings:
        print("platform-specific code found:")
        for relative, number, text, why in findings:
            print("  %s:%d  %s\n      (%s)" % (relative, number, text, why))
        return 1
    print("platform neutral: %d source file(s), no platform macros, headers or shells" % len(SOURCES))
    return 0


if __name__ == "__main__":
    sys.exit(main())
