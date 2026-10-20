# Building the universal build

The same sources build the app on macOS, Linux and Windows. Qt 6.5 or newer is required, with the
Core, Gui and Widgets modules; nothing else, and no platform-specific code (enforced — see
*Keeping it portable*).

## Quick start

```sh
cmake -S . -B build -DCMAKE_PREFIX_PATH=/path/to/qt
cmake --build build
ctest --test-dir build --output-on-failure
```

`--render` flattens a project to a PNG without a window, which is what CI and the golden-image
comparison use:

```sh
./build/make_sample samples        # writes samples/Demo.comp and samples/Demo.png
./build/compositor --render samples/Demo.comp /tmp/out.png
```

## Per platform

### macOS

```sh
brew install qt cmake ninja
cmake -S . -B build -G Ninja -DCMAKE_PREFIX_PATH="$(brew --prefix qt)"
cmake --build build
ctest --test-dir build --output-on-failure
```

The app is a plain executable rather than a `.app` bundle: it needs no resources beyond Qt's own
plugins, so `./build/compositor` runs directly. Building a bundle (`MACOSX_BUNDLE`) is a packaging
step this project has not needed yet.

### Linux

```sh
sudo apt install build-essential cmake ninja-build qt6-base-dev
cmake -S . -B build -G Ninja
cmake --build build
ctest --test-dir build --output-on-failure
```

Image format plugins (JPEG, TIFF, WebP) come with `qt6-image-formats-plugins`. Without them the
formats that are missing are refused with a reason rather than silently mis-saved.

### Windows

Two supported toolchains:

**MSYS2 (what this checkout is developed and tested with)**

```powershell
$env:PATH = 'A:\msys64\ucrt64\bin;' + $env:PATH
cmake -S . -B build -G Ninja -DCMAKE_PREFIX_PATH=A:/msys64/ucrt64
cmake --build build
ctest --test-dir build --output-on-failure
```

**MSVC**

```powershell
cmake -S . -B build -G Ninja -DCMAKE_PREFIX_PATH=C:/Qt/6.7.2/msvc2022_64
cmake --build build
ctest --test-dir build --output-on-failure
```

Tests run headless; set `QT_QPA_PLATFORM=offscreen` if a `QApplication` is created and the machine
has no display (the Linux CI job does this).

## Presets

`CMakePresets.json` has one configure, build and test preset per platform (`windows-msys`,
`macos`, `linux`). Each is conditioned on the host, so `cmake --list-presets` shows only the ones
that apply:

```sh
cmake --preset macos
cmake --build --preset macos
ctest --preset macos
```

## CI

`.github/workflows/build.yml` builds and tests all three platforms on every push, runs the purity
target, renders the sample project and keeps the PNG's SHA-256 as an artifact. Two jobs producing
the same hash is the evidence that the algorithm layer is the same code everywhere; a difference
is either a Qt/FreeType version difference or a real portability bug.

## Keeping it portable

Two checks stand behind the promise, and both run in CI:

- `core_purity` (CMake target) — `core/` may include Qt Core and Qt Gui only: no widgets, no QML,
  no `#ifdef` on the platform. This is what keeps the algorithm layer liftable into another UI.
- `platform_audit` (CMake target and CTest test) — the whole tree, for platform macros, platform
  headers, hard-coded Windows paths and shelling out.

A third check guards the output rather than the source:

- `golden_demo` (CTest test) — renders the sample project and compares it with
  `tests/golden/<platform>/Demo.png`. Two runs of the same build are byte-identical, so a failure means the
  rendering changed. On a platform other than the one the baseline came from, use
  `python3 tools/golden_test.py --tolerance 2`, which compares pixels instead of bytes and allows
  the small differences Qt/FreeType versions introduce. `--record` rewrites the baseline, and is a
  deliberate, reviewable change rather than something to run to make a failure go away.
- `golden_scenes` (CTest test) — `tools/make_scenes` builds four small projects (all 24 blend
  modes as strips, masks with clipping, rotated/flipped geometry, brush strokes with an erase and
  a heal) and `tools/golden_scenes.py` compares each with `tests/golden/<platform>/scenes/`. Same rules as
  above: exact bytes by default, `--tolerance` for cross-platform, `--record` to renew.

```sh
cmake --build build --target core_purity
cmake --build build --target platform_audit
```

## What is platform-dependent, on purpose

- **Text rasterizing** goes through Qt's font engine, so glyphs differ in shape between macOS
  (Core Text) and Linux/Windows (FreeType). Documented as not pixel-identical.
- **RAW decoding and object selection** are absent rather than stubbed: the original uses
  Core Image's RAW pipeline and Vision models, which have no portable equivalent in this project.
- **The window chrome** is Qt's, so menus and dialogs follow each platform's conventions rather
  than the macOS app's custom toolbar.
