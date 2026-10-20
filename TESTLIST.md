# Test list

The whole suite, written down so a full run is a known list rather than "whatever ctest finds".
Run everything with:

```
ctest --test-dir build --output-on-failure
```

`core_tests` is one CTest entry that runs 136 test groups in-process; the rest are separate commands.
The commands below are copied from `CMakeLists.txt`; paths are shortened with `…`.

## Algorithm, registry and documentation gates (4)

| # | Name | What it holds | How it runs |
|---|---|---|---|
| 1 | `core_tests` | 136 groups: blend formulas, coverage, compositing, geometry, PSD readers and writers, colour, raw, text, scopes, selection, history and the rest | `core_tests.exe`, exit 0 with `PASS: 0 failure(s)` |
| 2 | `testregistry` | Every `void test*()` in the suite is listed in the runner table, so none is silently dead | `python tools/check_tests_registered.py` |
| 3 | `doccounts` | The counts the documents claim (test groups, CTest entries) match the tree | `python tools/check_doc_counts.py` |
| 4 | `platform_neutrality` | No platform macros, platform headers or shell escapes anywhere in the sources | `python tools/check_platform_neutrality.py` |

## Pixel goldens (2)

| # | Name | What it holds | How it runs |
|---|---|---|---|
| 5 | `golden_demo` | A render of `samples/Demo.comp` against `tests/golden/<platform>/Demo.png` | `python tools/golden_test.py` |
| 6 | `golden_scenes` | Six scene renders against `tests/golden/<platform>/scenes/` | `python tools/golden_scenes.py` |

## Scripted window checks (5)

| # | Name | What it holds | How it runs |
|---|---|---|---|
| 7 | `hot_reload` | A project edited on disk reloads in the window | `python tools/watch_test.py` |
| 8 | `navigator` | The navigator's framing and zoom steps | `python tools/navigator_test.py` |
| 9 | `tabs` | Several projects open as tabs, each with its own document | `python tools/tabs_test.py` |
| 10 | `rawsheet` | The Camera Raw panel's sheet layout | `python tools/rawsheet_test.py` |
| 11 | `rawsheetshot` | The same sheet rendered to a picture | `python tools/rawsheet_shot_test.py` |

## The app checking itself through a switch (18)

| # | Name | What it holds | How it runs |
|---|---|---|---|
| 12 | `distortcheck` | Free transform: handles, preview, commit, pixels change | `compositor --distortcheck samples/Demo.comp <out.png>` |
| 13 | `cursorcheck` | The zoom tool's drag direction, option flip and release | `compositor --cursorcheck` |
| 14 | `gpucheck` | The GPU canvas against the CPU compositor, whole and tiled; says "skipped" when the build has no GPU path | `compositor --gpucheck` |
| 15 | `panels` | The docks exist, float and dock again | `compositor --panels` |
| 16 | `scrub` | Dragging across a number field changes its value | `compositor --scrub` |
| 17 | `stroke` | Painting and compositing timings on `samples/Demo.comp` | `compositor --stroke samples/Demo.comp <out.png>` |
| 18 | `layerthumbs` | Layer thumbnails match their layers | `compositor --layerthumbs samples/Demo.comp` |
| 19 | `navigatorzoom` | Zooming from the navigator follows the pointer | `compositor --navigatorzoom samples/Demo.comp` |
| 20 | `colorpanel` | The colour panel's readout and sliders | `compositor --colorpanel` |
| 21 | `grouplayers` | Grouping, ungrouping and folder order | `compositor --grouplayers samples/Demo.comp` |
| 22 | `autoselect` | Selecting a layer puts the right tool state in place | `compositor --autoselect samples/Demo.comp` |
| 23 | `maskalone` | Editing a mask alone shows the mask | `compositor --maskalone samples/Demo.comp` |
| 24 | `hdrexportcheck` | EXR export writes the expected half floats | `compositor --hdrexportcheck <dir>` |
| 25 | `transformpress` | Pressing in a transform box starts the expected drag | `compositor --transformpress <dir>` |
| 26 | `filterline` | The filter preview line follows the pointer | `compositor --filterline <dir>` |
| 27 | `edittext` | Editing a text layer keeps its record and history | `compositor --edittext <dir>` |
| 28 | `textpreview` | The colour picker previews text and reverts byte for byte | `compositor --textpreview <dir>` |
| 29 | `texttype` | Typing on the canvas redraws in place | `compositor --texttype <dir>` |

## Notes

- `golden_*` need a baseline for the platform being run; a missing baseline fails and prints the
  exact path it looked for. See `tests/golden/README.md`.
- `gpucheck` passes on a machine without a usable GPU backend: the point is agreement between two
  paths, not owning a graphics device. The GPU path is off by default; turn it on with
  `-DCOMP_GPU_CANVAS=ON`.
- `core/` is held to Qt Core and Qt Gui only; `platform_neutrality` enforces that and the absence of
  platform branches, which is why optional back ends live in separate files chosen by CMake
  (`ColorConvertLcms.cpp` / `ColorConvertPlain.cpp`, `GpuCanvasRhi.cpp` / `GpuCanvasNone.cpp`).
