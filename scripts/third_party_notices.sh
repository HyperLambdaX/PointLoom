#!/usr/bin/env bash
# Writes the licence files that ship inside PointLoom.app (SPEC 13, M7):
#   <dir>/LICENSE.txt            PointLoom's own licence (MIT)
#   <dir>/ThirdPartyNotices.txt  every vendored library compiled into the app,
#                                with its version, source and full licence text
# Called by the App target's build phase with the Resources folder; also
# usable by hand: scripts/third_party_notices.sh /tmp/notices
# Catch2 and liblzf are used by the tests only and are not part of the app.
set -euo pipefail

repo="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
out="${1:?usage: third_party_notices.sh <output folder>}"
mkdir -p "${out}"
cp "${repo}/LICENSE" "${out}/LICENSE.txt"

notices="${out}/ThirdPartyNotices.txt"
{
  echo "PointLoom includes the following third-party software."
  echo "Each entry lists the version, where it comes from and its licence."
  echo
  section() {  # name, version, source, licence name, licence file...
    local name="$1" version="$2" source="$3" licence="$4"
    shift 4
    echo "================================================================================"
    echo "${name} ${version}"
    echo "Source: ${source}"
    echo "Licence: ${licence}"
    echo "================================================================================"
    echo
    for file in "$@"; do
      cat "${repo}/${file}"
      echo
    done
  }
  section "fast_float" "v8.3.3" "https://github.com/fastfloat/fast_float" \
    "MIT, Apache-2.0 or BSL-1.0, at your option (MIT text below)" \
    Core/third_party/fast_float/LICENSE-MIT
  section "Turbo colormap" "(2019-08-15)" \
    "https://gist.github.com/mikhailov-work/6a308c20e494d9e0ccc29036b28faa7a" \
    "Apache-2.0, Copyright 2019 Google LLC" \
    Core/third_party/turbo/LICENSE
  section "metal-cpp" "release/metal-cpp_macOS26.4_iOS26.4" "https://github.com/apple/metal-cpp" \
    "Apache-2.0, Copyright 2024 Apple Inc." \
    Metal/third_party/metal-cpp/LICENSE.txt
} > "${notices}"
