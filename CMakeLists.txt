cmake_minimum_required(VERSION 3.24)
project(CompositorUniversal VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_C_STANDARD 11)
set(CMAKE_AUTOMOC ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "" FORCE)
endif()

find_package(Qt6 6.5 REQUIRED COMPONENTS Core Gui Widgets)
qt_standard_project_setup()

if(MSVC)
  add_compile_options(/utf-8 /W3)
else()
  add_compile_options(-Wall -Wextra -Wno-unused-parameter)
endif()

add_subdirectory(core)
add_subdirectory(app)

# The frameless window's own title bar, and the single place that decides which cursor each part of
# the window shows, both part of the app target.
target_sources(compositor PRIVATE
    app/TitleBar.cpp app/TitleBar.h
    app/CursorPolicy.cpp app/CursorPolicy.h
    app/Ui.h)

# The interface strings go through ui::text, so the translation is an ordinary Qt one: a .ts file
# beside the sources, compiled to .qm at build time. Without lrelease the program still builds and
# shows its English source strings, which is also what an untranslated entry falls back to.
find_program(QT_LRELEASE NAMES lrelease lrelease-qt6)
if(QT_LRELEASE)
    set(_qm_file "${CMAKE_BINARY_DIR}/compositor_zh_CN.qm")
    add_custom_command(
        OUTPUT "${_qm_file}"
        COMMAND "${QT_LRELEASE}" "${CMAKE_CURRENT_SOURCE_DIR}/translations/compositor_zh_CN.ts" -qm "${_qm_file}"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/translations/compositor_zh_CN.ts"
        COMMENT "Compiling the Chinese translation"
        VERBATIM)
    target_sources(compositor PRIVATE "${_qm_file}")
    target_compile_definitions(compositor PRIVATE COMP_QM_FILE="${_qm_file}")
else()
    message(STATUS "translations: lrelease not found, the interface stays English")
endif()

add_subdirectory(tools)

# The algorithm layer may use Qt Core and Qt Gui, and nothing else: no widgets, no QML,
# no platform #ifdefs. Enforced at build time rather than promised in a document.
add_custom_target(core_purity
  COMMAND ${CMAKE_COMMAND} -DCORE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/core
          -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/CheckCorePurity.cmake
  COMMENT "core/ purity: no Qt Widgets/QML, no platform ifdefs"
  VERBATIM)
add_dependencies(comp_core core_purity)

# The whole tree, not just core/: no platform macros, platform headers or shelling out. Run by CI
# on every platform, so a change that only builds on one of them fails the other two as well.
find_package(Python3 COMPONENTS Interpreter QUIET)
if(Python3_FOUND)
  add_custom_target(platform_audit
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/check_platform_neutrality.py
    COMMENT "auditing the sources for platform-specific code"
    VERBATIM)
endif()

include(CTest)
if(BUILD_TESTING)
  add_subdirectory(tests)
  if(Python3_FOUND)
    # The Camera Raw tables are measured data, shipped beside the executable.
configure_file(${CMAKE_CURRENT_SOURCE_DIR}/assets/rawtables.bin ${CMAKE_CURRENT_BINARY_DIR}/assets/rawtables.bin COPYONLY)
configure_file(${CMAKE_CURRENT_SOURCE_DIR}/assets/rawshadows.bin ${CMAKE_CURRENT_BINARY_DIR}/assets/rawshadows.bin COPYONLY)

        add_test(NAME distortcheck
             COMMAND compositor --distortcheck ${CMAKE_CURRENT_SOURCE_DIR}/samples/Demo.comp
                     ${CMAKE_CURRENT_BINARY_DIR}/distortcheck.png)
    set_tests_properties(distortcheck PROPERTIES PASS_REGULAR_EXPRESSION "distortcheck ok")
    # A runner that is written but never listed in the table silently never runs, so the build
    # checks the table against the definitions.
    add_test(NAME testregistry
             COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/check_tests_registered.py)
    set_tests_properties(testregistry PROPERTIES WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
    # The GPU canvas against the CPU compositor. A machine without the GPU path, or a build without
    # it, says so and passes: the check is about agreement, not about having a GPU.
    add_test(NAME gpucheck COMMAND compositor --gpucheck)
    set_tests_properties(gpucheck PROPERTIES PASS_REGULAR_EXPRESSION "gpucheck ok|gpucheck skipped")
    add_test(NAME cursorcheck COMMAND compositor --cursorcheck)
    set_tests_properties(cursorcheck PROPERTIES PASS_REGULAR_EXPRESSION "cursorcheck ok")
    add_test(NAME doccounts COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/check_doc_counts.py)
    set_tests_properties(doccounts PROPERTIES WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
    add_test(NAME platform_neutrality
             COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/check_platform_neutrality.py)
    # The sample project must render to the recorded picture, which is what catches a rendering
    # change nobody meant to make.
    add_test(NAME golden_demo
             COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/golden_test.py)
    # Four small scenes, one per area: blending, masks and clipping, geometry, brushes.
    add_test(NAME golden_scenes
             COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/golden_scenes.py)
    # An open project notices an edit made from outside: one reload, at the new size.
    add_test(NAME hot_reload
             COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/watch_test.py)
    # Clicking the navigator thumbnail pans the canvas to the place that was clicked.
    add_test(NAME navigator
             COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/navigator_test.py)
    # Dragging a tab reorders the documents and keeps the shown one shown.
    add_test(NAME tabs
             COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/tabs_test.py)
    # The dock panels can float away and dock again, which is what the original's panels do.
    add_test(NAME panels COMMAND compositor --panels)
    set_tests_properties(panels PROPERTIES PASS_REGULAR_EXPRESSION "all movable and floatable 1")
    # Dragging across a number field in the tool header changes its value.
    add_test(NAME scrub COMMAND compositor --scrub)
    set_tests_properties(scrub PROPERTIES PASS_REGULAR_EXPRESSION "scrub brushSize: 30 -> 130")
    # A brush stroke painted through real mouse events lands on the layer.
    add_test(NAME stroke COMMAND compositor --stroke
             ${CMAKE_CURRENT_SOURCE_DIR}/samples/Demo.comp ${CMAKE_CURRENT_BINARY_DIR}/stroke-test.png)
    set_tests_properties(stroke PROPERTIES PASS_REGULAR_EXPRESSION "stroked and wrote")
    # A camera raw opens through the develop sheet: the controls the file allows, the camera's own
    # reading, and nothing edited to start with.
    add_test(NAME rawsheet
             COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/rawsheet_test.py)
    set_tests_properties(rawsheet PROPERTIES
                         ENVIRONMENT "COMPOSITOR_EXE=$<TARGET_FILE:compositor>")
    # The develop sheet, drawn: the picture, the waveform strip under it with its lines visible, and
  # the controls below. This is the check that the panel work is on screen, not only in code.
  add_test(NAME rawsheetshot
           COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/rawsheet_shot_test.py)
  set_tests_properties(rawsheetshot PROPERTIES
    ENVIRONMENT "COMPOSITOR_EXE=$<TARGET_FILE:compositor>")  # The layer list shows each layer against a checkerboard, shaped like the canvas.
    add_test(NAME layerthumbs COMMAND compositor --layerthumbs ${CMAKE_CURRENT_SOURCE_DIR}/samples/Demo.comp)
    set_tests_properties(layerthumbs PROPERTIES PASS_REGULAR_EXPRESSION "layerthumbs 7 of 7")
    # The navigator's zoom slider spans one percent to eight hundred, geometrically spaced, and
    # follows the canvas when something else changes the zoom.
    add_test(NAME navigatorzoom
             COMMAND compositor --navigatorzoom ${CMAKE_CURRENT_SOURCE_DIR}/samples/Demo.comp)
    set_tests_properties(navigatorzoom PROPERTIES PASS_REGULAR_EXPRESSION "navigatorzoom ok")
    # The color panel takes a typed hex (full and shorthand), refuses what is not a color, and keeps
    # the two swatches apart.
    add_test(NAME colorpanel COMMAND compositor --colorpanel)
    set_tests_properties(colorpanel PROPERTIES PASS_REGULAR_EXPRESSION "colorpanel ok")
    # Layer > Group Layers wraps the selected layer in a folder, which takes its place.
    add_test(NAME grouplayers COMMAND compositor --grouplayers ${CMAKE_CURRENT_SOURCE_DIR}/samples/Demo.comp)
    set_tests_properties(grouplayers PROPERTIES PASS_REGULAR_EXPRESSION "grouplayers ok")
    # Auto-Select Layer: a press with the Move tool picks the topmost layer under the pointer, and
    # leaving it off keeps the active layer.
    add_test(NAME autoselect COMMAND compositor --autoselect ${CMAKE_CURRENT_SOURCE_DIR}/samples/Demo.comp)
    set_tests_properties(autoselect PROPERTIES PASS_REGULAR_EXPRESSION "autoselect ok")
    # Show Mask Alone: the canvas shows the mask in gray instead of the picture, and comes back.
    add_test(NAME maskalone COMMAND compositor --maskalone ${CMAKE_CURRENT_SOURCE_DIR}/samples/Demo.comp)
    set_tests_properties(maskalone PROPERTIES PASS_REGULAR_EXPRESSION "maskalone ok")
    # An HDR document exported to EXR keeps what is past white, all the way through save and reload.
    add_test(NAME hdrexportcheck COMMAND compositor --hdrexportcheck ${CMAKE_CURRENT_BINARY_DIR}/hdrexport-test)
    set_tests_properties(hdrexportcheck PROPERTIES PASS_REGULAR_EXPRESSION "hdrexportcheck ok")
    # Option-dragging with the Move tool leaves the original and moves a copy of it.
    add_test(NAME transformpress COMMAND compositor --transformpress ${CMAKE_CURRENT_BINARY_DIR}/press-test)
    set_tests_properties(transformpress PROPERTIES PASS_REGULAR_EXPRESSION "transformpress ok")
    # Filter > Progressive Blur places its line on the layer, the ends drag, and Enter applies it.
    add_test(NAME filterline COMMAND compositor --filterline ${CMAKE_CURRENT_BINARY_DIR}/line-test)
    set_tests_properties(filterline PROPERTIES PASS_REGULAR_EXPRESSION "filterline ok")
    # Editing a text layer draws it again from the record and keeps the string.
    add_test(NAME edittext COMMAND compositor --edittext ${CMAKE_CURRENT_BINARY_DIR}/text-test)
    set_tests_properties(edittext PROPERTIES PASS_REGULAR_EXPRESSION "edittext ok")
    # A text dialog's preview shows the draft, cancelling restores the pixels, committing keeps them.
    add_test(NAME textpreview COMMAND compositor --textpreview ${CMAKE_CURRENT_BINARY_DIR}/preview-test)
    set_tests_properties(textpreview PROPERTIES PASS_REGULAR_EXPRESSION "textpreview ok")
    # Typing into a text layer in the canvas: the caret goes where the layer was clicked, what is
    # typed is drawn as it is typed, Return keeps it and Escape puts the pixels and the string back.
    add_test(NAME texttype COMMAND compositor --texttype ${CMAKE_CURRENT_BINARY_DIR}/type-test)
    set_tests_properties(texttype PROPERTIES PASS_REGULAR_EXPRESSION "texttype ok")
  endif()
endif()
