#!/usr/bin/env bash
# Builds the standard Release app (no Debug menu), signs it ad hoc and zips it
# for GitHub Releases (SPEC 13: no Developer ID signing or notarization yet;
# README explains how to open it the first time).
#   scripts/package_release.sh [-o <output folder>]   (default: <repo>/dist)
# Output: PointLoom-<version>-macOS-arm64.zip and its .sha256 next to it.
# Publishing is a separate, manual step, for example:
#   gh release create v<version> dist/PointLoom-<version>-macOS-arm64.zip* --title "PointLoom <version>"
set -euo pipefail

repo="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
out="${repo}/dist"
while getopts "o:h" opt; do
  case "${opt}" in
    o) out="${OPTARG}" ;;
    *) sed -n '2,8p' "${BASH_SOURCE[0]}"; exit 2 ;;
  esac
done

cd "${repo}"
command -v xcodegen >/dev/null || { echo "package_release: xcodegen is missing (brew install xcodegen)" >&2; exit 2; }
xcodegen generate --quiet
derived="${repo}/build-release"
# Strip debug symbols before signing. They can embed the developer's absolute
# source and build paths even when the separate dSYM is left out of the ZIP.
xcodebuild -project PointLoom.xcodeproj -scheme PointLoom -configuration Release \
  -derivedDataPath "${derived}" -destination 'platform=macOS,arch=arm64' \
  DEPLOYMENT_POSTPROCESSING=YES STRIP_INSTALLED_PRODUCT=YES STRIP_STYLE=debugging -quiet build
app="${derived}/Build/Products/Release/PointLoom.app"
executable="${app}/Contents/MacOS/PointLoom"
version="$(/usr/libexec/PlistBuddy -c "Print :CFBundleShortVersionString" "${app}/Contents/Info.plist")"

if LC_ALL=C grep -aFq -e "${repo}/" -e '/Users/' "${executable}"; then
  echo "package_release: local paths remain in the executable" >&2
  exit 1
fi
# The standard Release has no Debug menu or benchmarks (they need the DEBUG condition).
if LC_ALL=C grep -aFq 'Measure File Switching' "${executable}"; then
  echo "package_release: the Debug menu is in the binary; build the standard Release" >&2
  exit 1
fi
for file in LICENSE.txt ThirdPartyNotices.txt; do
  [[ -s "${app}/Contents/Resources/${file}" ]] || { echo "package_release: ${file} is missing from the app" >&2; exit 1; }
done

codesign --force --deep --options runtime --sign - "${app}"
codesign --verify --deep --strict "${app}"

mkdir -p "${out}"
zip="${out}/PointLoom-${version}-macOS-arm64.zip"
rm -f "${zip}" "${zip}.sha256"
ditto -c -k --sequesterRsrc --keepParent "${app}" "${zip}"
(cd "${out}" && shasum -a 256 "$(basename "${zip}")" > "$(basename "${zip}").sha256")
echo "PointLoom ${version}: ${zip}"
cat "${zip}.sha256"
