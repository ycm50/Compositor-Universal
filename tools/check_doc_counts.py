#!/usr/bin/env python3
"""Check that the numbers the docs quote about the test suite are the real ones.

The documents say how many assertion groups and how many CTest entries this build has. Those numbers
go stale the moment a test is added, and a slightly wrong number is the kind of thing a reader cannot
notice — this makes the build notice instead.

Run it directly, or as the `doccounts` CTest entry:

    python tools/check_doc_counts.py
"""

import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
DOCS = ROOT / "docs"


def count_groups() -> int:
    """How many assertion groups CoreTests registers: the `{"name", testFunc}` table."""
    source = (ROOT / "tests" / "CoreTests.cpp").read_text(encoding="utf-8", errors="replace")
    return len(re.findall(r'^\s*\{\s*"[^"]+"\s*,\s*[A-Za-z_]\w*\s*\}\s*,', source, re.MULTILINE))


def count_ctest_entries() -> int:
    """How many CTest entries the CMake files declare. `core_tests` lives in its own subdirectory,
    so every CMakeLists in the tree counts, build trees excluded."""
    total = 0
    for cmake in ROOT.rglob("CMakeLists.txt"):
        if any(part.startswith("build") for part in cmake.parts):
            continue
        source = cmake.read_text(encoding="utf-8", errors="replace")
        total += len(re.findall(r"^\s*add_test\s*\(\s*NAME\s+", source, re.MULTILINE))
    return total


def documented(pattern: str, path: pathlib.Path) -> int | None:
    """The first integer the pattern captures in `path`, or None when it does not match."""
    if not path.exists():
        return None
    text = path.read_text(encoding="utf-8", errors="replace")
    found = re.search(pattern, text)
    return int(found.group(1)) if found else None


def main() -> int:
    groups = count_groups()
    ctest_entries = count_ctest_entries()

    # Each of these is a place a reader is told a number; each has to agree with the code.
    claims = [
        ("docs/ACCEPTANCE.md, test groups", documented(r"\*\*(\d+)\s+test groups\*\*", DOCS / "ACCEPTANCE.md"), groups),
        ("docs/ACCEPTANCE.md, CTest entries", documented(r"\*\*(\d+)\*\*\s+CTest entries", DOCS / "ACCEPTANCE.md"),
         ctest_entries),
        ("docs/PORTING.md, test groups", documented(r"(\d+)\s*组、", DOCS / "PORTING.md"), groups),
        ("docs/PORTING.md, CTest entries", documented(r"共\s*\*\*(\d+)\*\*\s*项", DOCS / "PORTING.md"), ctest_entries),
    ]

    problems = []
    for label, claim, actual in claims:
        if claim is None:
            problems.append(f"{label}: the number could not be found in the document (its wording changed?)")
        elif claim != actual:
            problems.append(f"{label}: the document says {claim}, the suite has {actual}")

    if problems:
        for problem in problems:
            print(problem)
        print("update the documents, or fix the patterns in tools/check_doc_counts.py")
        return 1
    print(f"doc counts ok: {groups} test groups, {ctest_entries} CTest entries")
    return 0


if __name__ == "__main__":
    sys.exit(main())
