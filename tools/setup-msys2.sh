#!/bin/bash
# Everything the Windows build needs, from MSYS2's UCRT64 repository. Run it in an MSYS2 UCRT64
# shell (the one from the UCRT64 start menu entry), not in cmd or PowerShell:
#
#   bash tools/setup-msys2.sh
#
# Optional pieces are marked below: the build works without them, it just says so at configure time
# and leaves the matching feature out.
set -e

pacman -Syu --noconfirm

pacman -S --needed --noconfirm \
    base-devel \
    mingw-w64-ucrt-x86_64-gcc \
    mingw-w64-ucrt-x86_64-cmake \
    mingw-w64-ucrt-x86_64-ninja \
    mingw-w64-ucrt-x86_64-python \
    mingw-w64-ucrt-x86_64-qt6-base \
    mingw-w64-ucrt-x86_64-lcms2

# Optional: colour management for embedded ICC profiles (ColorConvertLcms.cpp, chosen by CMake).
# Without lcms2 the reader still opens PSD files and reads their numbers as sRGB.
#
# Optional: the GPU canvas (GpuCanvasRhi.cpp). It needs the Vulkan headers and loader at build time
# and shaderc/glslang behind qsb, which ships with Qt's shader tools.
pacman -S --needed --noconfirm \
    mingw-w64-ucrt-x86_64-vulkan-headers \
    mingw-w64-ucrt-x86_64-vulkan-loader \
    mingw-w64-ucrt-x86_64-shaderc \
    mingw-w64-ucrt-x86_64-glslang \
    mingw-w64-ucrt-x86_64-qt6-shadertools

echo "--- versions ---"
g++ --version | head -1
cmake --version | head -1
qmake6 -query QT_VERSION 2>/dev/null || echo "qmake6 not on PATH; Qt is still in ucrt64/bin"
