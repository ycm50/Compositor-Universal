#!/usr/bin/env python3
"""Check that every test function in the suite is actually registered.

`tests/CoreTests.cpp` declares its runners as `void testSomething()` and then lists them in a table
of `{"name", testSomething},` entries. A function that is written but never listed compiles, passes
`core_tests` happily, and silently does nothing — that mistake has been made more than once here, so
the build checks for it instead of trusting memory.

Run it directly, or as the `testregistry` CTest entry:

    python tools/check_tests_registered.py
"""

import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
SUITE = ROOT / "tests" / "CoreTests.cpp"


def main() -> int:
    source = SUITE.read_text(encoding="utf-8", errors="replace")

    # A runner is a function whose name starts with `test`, at file scope.
    defined = set(re.findall(r"^void\s+(test[A-Za-z0-9_]*)\s*\(\s*\)", source, re.MULTILINE))
    # The table lists them beside the name each one is reported under.
    registered = set(re.findall(r'\{\s*"[^"]+"\s*,\s*(test[A-Za-z0-9_]*)\s*\}', source))

    missing = sorted(defined - registered)
    dangling = sorted(registered - defined)

    problems = []
    for name in missing:
        problems.append(f"{name}() is written but never listed in the runner table (it would never run)")
    for name in dangling:
        problems.append(f"the runner table lists {name}() but no such function is defined")

    if problems:
        for problem in problems:
            print(problem)
        print("fix tests/CoreTests.cpp: the table is the only thing that makes a test run")
        return 1
    print(f"test registry ok: {len(registered)} runners listed, every defined runner is reachable")
    return 0


if __name__ == "__main__":
    sys.exit(main())
