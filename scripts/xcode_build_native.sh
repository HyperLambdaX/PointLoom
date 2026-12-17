#!/usr/bin/env bash
# Builds the C++ libraries (PointLoomCore, PointLoomMetal, PointLoomMacBridge)
# with CMake for the Xcode build. Invoked by the "PointLoomNative" aggregate
# target in project.yml; CMake stays the single source of truth for which
# files make up each library (docs/adr/ADR-020).
set -euo pipefail

# Xcode runs scripts with a minimal PATH; CMake usually lives in Homebrew.
export PATH="/opt/homebrew/bin:/usr/local/bin:${PATH}"

root="${PROJECT_DIR:?run from Xcode or set PROJECT_DIR}"
config="${CONFIGURATION:-Debug}"
out="${POINTLOOM_NATIVE_DIR:?POINTLOOM_NATIVE_DIR is not set}"
build_dir="${OBJROOT:?OBJROOT is not set}/PointLoomNative/cmake-${config}"

case "${config}" in
  Debug) build_type=Debug ;;
  *) build_type=Release ;;
esac

if ! command -v cmake > /dev/null; then
  echo "error: cmake not found (install it with 'brew install cmake')" >&2
  exit 1
fi

# Keep Xcode's per-target compiler variables out of CMake's toolchain detection.
unset CC CXX CFLAGS CXXFLAGS OBJCFLAGS OBJCXXFLAGS LDFLAGS

cmake -S "${root}" -B "${build_dir}" \
  -DCMAKE_BUILD_TYPE="${build_type}" \
  -DPOINTLOOM_BUILD_TESTS=OFF \
  -DPOINTLOOM_BUILD_TOOLS=OFF \
  -DCMAKE_ARCHIVE_OUTPUT_DIRECTORY="${out}" > /dev/null
cmake --build "${build_dir}" --target PointLoomMacBridge -j "$(sysctl -n hw.ncpu)"
