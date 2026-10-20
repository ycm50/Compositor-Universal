#!/bin/bash
# Everything the Linux build needs, on Debian/Ubuntu. Run it inside the distro, with sudo:
#
#   sudo bash tools/setup-linux.sh
#
# The same packages serve a plain Linux machine and a WSL one; WSL only adds the note about apt and
# IPv6 at the bottom. Qt 6.8 in Debian 13 (trixie) and Ubuntu 24.04's 6.4 both satisfy what this
# project asks for as long as the minimum in CMakeLists is met.
set -e

# WSL's virtual network often has no IPv6 route, so keep apt on IPv4 there.
if grep -qi microsoft /proc/version 2>/dev/null; then
    printf 'Acquire::ForceIPv4 "true";\n' > /etc/apt/apt.conf.d/99force-ipv4
fi

apt-get update -qq

# Required: compiler, build system, Qt 6 base (QtCore and QtGui are all core/ uses).
DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends \
    build-essential cmake ninja-build pkg-config git ca-certificates \
    qt6-base-dev qt6-base-dev-tools libgl-dev python3

# Optional: colour management for embedded ICC profiles (ColorConvertLcms.cpp, chosen by CMake).
# Optional: the GPU canvas needs the Vulkan headers and glslang behind qsb, which ships with Qt.
DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends \
    liblcms2-dev libvulkan-dev vulkan-tools glslang-tools qt6-shadertools-dev || true

echo "--- versions ---"
cmake --version | head -1
g++ --version | head -1
dpkg -l qt6-base-dev 2>/dev/null | tail -1

# The headless run the CI uses, for the core suite only (no display needed):
#   cmake -S . -B build-linux -DBUILD_TESTING=ON
#   cmake --build build-linux --target core_tests -j"$(nproc)"
#   QT_QPA_PLATFORM=offscreen ./build-linux/tests/core_tests
