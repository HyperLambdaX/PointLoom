#!/usr/bin/env bash
# Self-test for check_core_purity.sh: a clean tree must pass, and each kind of
# violation must be detected. Registered as a ctest case.
set -euo pipefail

script_dir="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
checker="${script_dir}/check_core_purity.sh"
work="$(mktemp -d "${TMPDIR:-/tmp}/purity-selftest.XXXXXX")"
trap 'rm -rf "${work}"' EXIT

make_tree() {
  local dir="$1"
  rm -rf "${dir}"
  mkdir -p "${dir}/src" "${dir}/include/pointloom" "${dir}/third_party/vendor"
  printf '#include <vector>\nint f();\n' > "${dir}/src/ok.cpp"
  printf 'add_library(Core STATIC src/ok.cpp)\n' > "${dir}/CMakeLists.txt"
  # Third-party code is exempt.
  printf '#ifdef __APPLE__\n#include <TargetConditionals.h>\n#endif\n' > "${dir}/third_party/vendor/v.h"
}

expect_pass() {
  if ! bash "${checker}" "$1" > /dev/null 2>&1; then
    echo "FAIL: expected clean tree to pass ($2)"; exit 1
  fi
}

expect_fail() {
  if bash "${checker}" "$1" > /dev/null 2>&1; then
    echo "FAIL: violation not detected ($2)"; exit 1
  fi
}

tree="${work}/Core"
make_tree "${tree}"; expect_pass "${tree}" "clean"

cases=(
  '#include <dispatch/dispatch.h>'
  '#include <CoreFoundation/CoreFoundation.h>'
  '#import <Foundation/Foundation.h>'
  '#include <simd/simd.h>'
  '#include <os/log.h>'
  '#include <objc/runtime.h>'
  '#include <Metal/Metal.hpp>'
  '#include <QuartzCore/CAMetalLayer.h>'
  '#include <TargetConditionals.h>'
  '#if defined(__APPLE__)'
  '#ifdef __OBJC__'
  '@import Foundation;'
)
for line in "${cases[@]}"; do
  make_tree "${tree}"
  printf '%s\n' "${line}" >> "${tree}/include/pointloom/bad.hpp"
  expect_fail "${tree}" "${line}"
done

make_tree "${tree}"
printf 'target_link_libraries(Core PRIVATE "-framework Metal")\n' >> "${tree}/CMakeLists.txt"
expect_fail "${tree}" "framework in CMake"

make_tree "${tree}"
printf 'int x;\n' > "${tree}/src/bad.mm"
expect_fail "${tree}" "Objective-C++ source"

echo "test_check_core_purity: OK"
