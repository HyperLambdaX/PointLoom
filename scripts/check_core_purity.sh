#!/usr/bin/env bash
# Core purity check (SPEC 10): PointLoomCore must not depend on Apple-only
# headers, macros or frameworks. Compiling on a Mac proves nothing, because the
# compiler finds the Apple SDK anyway, so this script greps for them instead.
#
# Usage: scripts/check_core_purity.sh [CORE_DIR]   (default: <repo>/Core)
# Scans every source and CMake file under CORE_DIR except CORE_DIR/third_party.
set -euo pipefail

script_dir="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
core_dir="${1:-${script_dir}/../Core}"
if [[ ! -d "${core_dir}" ]]; then
  echo "check_core_purity: directory not found: ${core_dir}" >&2
  exit 2
fi
core_dir="$(cd "${core_dir}" && pwd)"

# Forbidden in C/C++ sources and headers.
source_pattern='#[[:space:]]*(include|import)[[:space:]]*[<"](dispatch/|CoreFoundation/|Foundation/|simd/|os/|objc/|Metal|QuartzCore/|TargetConditionals\.h)|__APPLE__|__OBJC__|@import'
# Forbidden in CMake files: linking or locating any framework.
cmake_pattern='-framework|\.framework|FRAMEWORK'

failed=0

while IFS= read -r -d '' file; do
  if matches="$(grep -nE "${source_pattern}" "${file}")"; then
    while IFS= read -r line; do
      echo "PURITY VIOLATION: ${file#"${core_dir}"/}:${line}"
    done <<< "${matches}"
    failed=1
  fi
done < <(find "${core_dir}" -path "${core_dir}/third_party" -prune -o -type f \
  \( -name '*.h' -o -name '*.hh' -o -name '*.hpp' -o -name '*.hxx' -o -name '*.inl' -o -name '*.ipp' \
     -o -name '*.c' -o -name '*.cc' -o -name '*.cpp' -o -name '*.cxx' -o -name '*.m' -o -name '*.mm' \) -print0)

while IFS= read -r -d '' file; do
  if matches="$(grep -niE -- "${cmake_pattern}" "${file}")"; then
    while IFS= read -r line; do
      echo "PURITY VIOLATION (framework in CMake): ${file#"${core_dir}"/}:${line}"
    done <<< "${matches}"
    failed=1
  fi
done < <(find "${core_dir}" -path "${core_dir}/third_party" -prune -o -type f \
  \( -name 'CMakeLists.txt' -o -name '*.cmake' \) -print0)

# Objective-C sources have no place in the core at all.
if objc_files="$(find "${core_dir}" -path "${core_dir}/third_party" -prune -o -type f \( -name '*.m' -o -name '*.mm' -o -name '*.swift' \) -print)" \
   && [[ -n "${objc_files}" ]]; then
  while IFS= read -r f; do echo "PURITY VIOLATION (non-C++ source): ${f#"${core_dir}"/}"; done <<< "${objc_files}"
  failed=1
fi

if [[ ${failed} -ne 0 ]]; then
  echo "check_core_purity: FAILED (${core_dir})" >&2
  exit 1
fi
echo "check_core_purity: OK (${core_dir})"
