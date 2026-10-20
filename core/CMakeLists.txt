add_library(comp_core STATIC
  EngineData.cpp
PsdDescriptor.cpp
PsdText.cpp
    PsdVector.cpp
BlurBrush.cpp
Histogram.cpp
    RawTables.cpp
    RawShadows.cpp
    RawEffects.cpp
    RawOptics.cpp
    RawDetail.cpp
    RawPreview.cpp
    Curve.cpp
    Scopes.cpp
    Geometry.cpp
TabLayout.cpp
Types.cpp
  Blend.cpp
  Surface.cpp
  PixelFilters.cpp
  Project.cpp
  CompPackage.cpp
  Psd.cpp
ColorConvert.h
GpuCanvas.h
  PsdAdjustments.cpp
  Downsample.cpp
  Tiles.cpp
  SmartEdit.cpp
  DeepLayer.cpp
  Thumbnail.cpp
  Sliders.cpp
  ColorPicker.cpp
  Raw.cpp
  Compositor.cpp
  Adjustment.cpp
  Effects.cpp
  Filters.cpp
  History.cpp
  Selection.cpp
  Brush.cpp
  Edits.cpp
  Search.cpp
  Layers.cpp
  Masks.cpp
  Shortcuts.cpp
  Wand.cpp
  Heal.cpp
  Gradient.cpp
  Shapes.cpp
  Text.cpp
  Clone.cpp
  Smudge.cpp
  Clipboard.cpp
  Snap.cpp
  Pixels.cpp
  Handles.cpp
  Exr.cpp
  Cmyk.cpp
  kernels/AdjustPixels.c
  kernels/LevelsPixels.c
  kernels/NoisePixels.c
  kernels/LensPixels.c
  kernels/WandPixels.c
  kernels/Inflate.c
  kernels/PatchPixels.c
  kernels/HealPixels.c
  kernels/DitherPixels.c
  kernels/DeepPixels.c
)

target_include_directories(comp_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(comp_core PUBLIC Qt6::Core Qt6::Gui)

# Colour management is optional: with lcms2 the reader can honour a PSD's embedded profile, without
# it the picture is read as sRGB and the reader says nothing about profiles. Two files implement the
# same two functions and CMake compiles one of them, so no shared source needs a feature macro.
find_library(LCMS2_LIBRARY NAMES lcms2 liblcms2)
find_path(LCMS2_INCLUDE_DIR NAMES lcms2.h)
if(LCMS2_LIBRARY AND LCMS2_INCLUDE_DIR)
    target_sources(comp_core PRIVATE ColorConvertLcms.cpp)
    target_include_directories(comp_core PRIVATE ${LCMS2_INCLUDE_DIR})
    target_link_libraries(comp_core PUBLIC ${LCMS2_LIBRARY})
    message(STATUS "colour management: lcms2 at ${LCMS2_LIBRARY}")
else()
    target_sources(comp_core PRIVATE ColorConvertPlain.cpp)
    message(STATUS "colour management: no lcms2, embedded profiles are read as sRGB")
endif()
target_compile_definitions(comp_core PRIVATE COMP_ASSET_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../assets")
# The GPU canvas is optional in the same way colour management is: with Qt's RHI headers, a shader
# builder and a Vulkan loader it gets its own file, without them the always-unavailable one. Shared
# code calls gpuInfo() and compositeLayersOnGpu() and never learns which of the two it got.
find_package(Vulkan QUIET)
find_program(QSB_EXECUTABLE NAMES qsb)
get_target_property(_qt_gui_includes Qt6::Gui INTERFACE_INCLUDE_DIRECTORIES)
set(QRHI_PRIVATE_INCLUDE "")
foreach(_include IN LISTS _qt_gui_includes)
    file(GLOB _found "${_include}/../QtGui/6.*/QtGui/private/qrhi_p.h")
    if(_found)
        list(GET _found 0 _qrhi)
        get_filename_component(_private "${_qrhi}" DIRECTORY)
        get_filename_component(_version "${_private}" DIRECTORY)
        get_filename_component(QRHI_PRIVATE_INCLUDE "${_version}" DIRECTORY)
        set(QRHI_VERSION_DIR "${_version}")
        break()
    endif()
endforeach()

# Off by default: the GPU canvas is still being brought up, and a default build has to stay a
# build a person can use. Turn it on with -DCOMP_GPU_CANVAS=ON.
option(COMP_GPU_CANVAS "Build the GPU canvas path (Qt RHI, shaders, Vulkan)" OFF)

if(COMP_GPU_CANVAS AND QSB_EXECUTABLE AND QRHI_PRIVATE_INCLUDE AND Vulkan_FOUND)
    set(_shader_out "${CMAKE_CURRENT_BINARY_DIR}/shaders")
    add_custom_command(
        OUTPUT "${_shader_out}/canvas.vert.qsb" "${_shader_out}/canvas.frag.qsb"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${_shader_out}"
        COMMAND "${QSB_EXECUTABLE}" --glsl "100es,120,150,330,440" --hlsl 50 --msl 12 -o "${_shader_out}/canvas.vert.qsb" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/canvas.vert"
        COMMAND "${QSB_EXECUTABLE}" --glsl "100es,120,150,330,440" --hlsl 50 --msl 12 -o "${_shader_out}/canvas.frag.qsb" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/canvas.frag"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/shaders/canvas.vert" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/canvas.frag"
        COMMENT "Building the canvas shaders"
        VERBATIM)
    target_sources(comp_core PRIVATE GpuCanvasRhi.cpp
                   "${_shader_out}/canvas.vert.qsb" "${_shader_out}/canvas.frag.qsb")
    # rhi/qrhi.h sits under .../QtGui/6.x.y/QtGui, and the private headers reach across into the
    # QtCore ones, so both version directories have to be on the include path.
    get_filename_component(_qt_gui_version_dir "${QRHI_PRIVATE_INCLUDE}" ABSOLUTE)
    cmake_path(NORMAL_PATH _qt_gui_version_dir)
    get_filename_component(_qt_include_root "${_qt_gui_version_dir}" DIRECTORY)
    get_filename_component(_qt_include_root "${_qt_include_root}" DIRECTORY)
    file(GLOB _core_private "${_qt_include_root}/QtCore/6.*/QtCore/private/qflatmap_p.h")
    message(STATUS "rhi roots: include=${_qt_include_root} core private=${_core_private}")
    set(QTCORE_PRIVATE_INCLUDE "")
    if(_core_private)
        list(GET _core_private 0 _core_header)
        get_filename_component(_core_private_dir "${_core_header}" DIRECTORY)
        get_filename_component(_core_private_dir "${_core_private_dir}" DIRECTORY)
        get_filename_component(QTCORE_PRIVATE_INCLUDE "${_core_private_dir}" DIRECTORY)
    endif()
    # Two levels each: one so `QtGui/private/...` and `QtCore/private/...` resolve, one so the
    # `private/...` includes those headers make of each other resolve.
    target_include_directories(comp_core PRIVATE
        "${QRHI_PRIVATE_INCLUDE}" "${QRHI_PRIVATE_INCLUDE}/QtGui"
        "${QTCORE_PRIVATE_INCLUDE}" "${QTCORE_PRIVATE_INCLUDE}/QtCore")
    target_compile_definitions(comp_core PRIVATE COMP_SHADER_DIR="${_shader_out}")
    message(STATUS "GPU canvas: on, shaders through ${QSB_EXECUTABLE}, Vulkan ${Vulkan_VERSION}")
else()
    target_sources(comp_core PRIVATE GpuCanvasNone.cpp)
    message(STATUS "GPU canvas: off (needs qsb, Qt RHI private headers and Vulkan)")
endif()