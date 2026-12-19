#!/bin/bash
# Build PointLoom's Finder DMG from the standard release target. macOS Bash 3.2.
# Finder reads the layout from the image. No UI scripting is required.
set -euo pipefail

usage() {
  cat <<'HELP'
From the PointLoom checkout:
  bash scripts/package_dmg.sh                   # private ad hoc test build
  bash scripts/package_dmg.sh --release         # same, named for publishing (release workflow)
  bash scripts/package_dmg.sh --background-only # export the multi-resolution TIFF
  bash scripts/package_dmg.sh --notarize        # Developer ID + submit DMG to Apple

Optional: -o DIR to override dist/. Rebuilding replaces the same output name.
PointLoom-Notary is the default Keychain profile. Override it with
POINTLOOM_NOTARY_PROFILE. Use POINTLOOM_SIGN_SHA1 to select a certificate
when you have more than one valid Developer ID Application identity.
No command publishes a GitHub release.
HELP
}
fail() { printf 'PointLoom DMG | %s\n' "$*" >&2; exit 1; }
need() { command -v "$1" >/dev/null 2>&1 || fail "Missing tool: $1"; }
mode=adhoc
root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd -P)"
out="$root/dist"
while [[ $# -gt 0 ]]; do
  case "$1" in
    --notarize|--background-only|--release)
      [[ "$mode" == adhoc ]] || fail 'Select just one build mode.'
      mode="${1#--}" ;;
    -o|--output)
      [[ $# -ge 2 && -n "${2:-}" ]] || fail 'Supply an output directory.'
      out="$2"; shift ;;
    -h|--help) usage; exit 0 ;;
    *) usage >&2; exit 2 ;;
  esac
  shift
done
[[ "$(uname -s)" == Darwin ]] || fail 'Run this script on macOS.'
assets="$root/packaging/dmg"
layout="$assets/finder_layout.py"
art="$assets/PointLoom-background.png"
[[ -s "$layout" && -s "$art" ]] || fail 'Copy packaging/dmg/ and scripts/package_dmg.sh together.'
for tool in sips tiffutil python3; do need "$tool"; done
mkdir -p "$out"
out="$(cd "$out" && pwd -P)"
cd "$root"
work="$(mktemp -d "$out/.pl-image.XXXXXXXX")"
mount="$work/volume"
attached=no
detach_image() {
  local attempt
  for attempt in 1 2 3 4 5; do
    if hdiutil detach "$mount" >/dev/null; then
      attached=no
      return 0
    fi
    sleep 2
  done
  return 1
}
cleanup() {
  local result=$?
  trap - EXIT INT TERM HUP
  if [[ "$attached" == yes ]]; then
    if ! detach_image; then
      printf 'Unmount manually: hdiutil detach %q\nKept %s\n' "$mount" "$work" >&2
      exit 1
    fi
  fi
  # Never remove a working directory that still contains a mounted volume.
  if [[ -d "$mount" ]] && python3 -IB -c 'import os,sys; sys.exit(not os.path.ismount(sys.argv[1]))' "$mount"; then
    printf 'Kept mounted path %s\n' "$mount" >&2
    exit 1
  fi
  rm -rf "$work"
  exit "$result"
}
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM
trap 'exit 129' HUP

# The Finder view and both TIFF representations share one set of dimensions.
layout_tool() { python3 -IB "$layout" "$@"; }
dimensions="$(layout_tool size)"
read -r width height <<< "$dimensions"
volume="$(layout_tool volume)"
tiff="$work/PointLoom-background.tiff"
for scale in 1 2; do
  dpi=$((72 * scale))
  rep="$work/back.tiff"
  if [[ "$scale" == 2 ]]; then rep="$work/back@2x.tiff"; fi
  sips -s format tiff -z "$((height * scale))" "$((width * scale))" \
    -s dpiWidth "$dpi" -s dpiHeight "$dpi" "$art" \
    --out "$rep" >/dev/null
done
tiffutil -cathidpicheck "$work/back.tiff" "$work/back@2x.tiff" -out "$tiff"
[[ -s "$tiff" ]] || fail 'TIFF assembly failed.'
if [[ "$mode" == background-only ]]; then
  mv -f "$tiff" "$out/PointLoom-background.tiff"
  printf '%s\n' "$out/PointLoom-background.tiff"
  exit 0
fi

[[ -f project.yml ]] || fail 'Run in the PointLoom project.'
for tool in xcodegen cmake xcodebuild xcrun hdiutil codesign plutil ditto shasum; do need "$tool"; done
if ! xcrun -sdk macosx metal --version >/dev/null 2>&1; then
  metal_dir="$(xcodebuild -showComponent MetalToolchain 2>/dev/null | awk -F': ' '/^Toolchain Search Path: / {print $2; exit}')"
  if [[ -n "$metal_dir" && -d "$metal_dir" ]]; then
    export EXTERNAL_TOOLCHAINS_DIR="$metal_dir"
  fi
fi
xcrun -sdk macosx metal --version >/dev/null 2>&1 ||
  fail 'Check Xcode and run xcodebuild -downloadComponent MetalToolchain.'
identity="${POINTLOOM_SIGN_SHA1:-}"
profile="${POINTLOOM_NOTARY_PROFILE:-PointLoom-Notary}"
if [[ "$mode" == notarize ]]; then
  need security
  xcrun --find notarytool >/dev/null
  xcrun --find stapler >/dev/null
  security find-identity -v -p codesigning > "$work/identities"
  awk '/"Developer ID Application: / {print toupper($2)}' "$work/identities" | sort -u > "$work/hashes"
  if [[ -z "$identity" ]]; then
    [[ "$(awk 'END {print NR}' "$work/hashes")" == 1 ]] ||
      fail 'Check security find-identity -v -p codesigning. Select one Developer ID Application with POINTLOOM_SIGN_SHA1.'
    identity="$(cat "$work/hashes")"
  fi
  identity="$(printf '%s' "$identity" | tr '[:lower:]' '[:upper:]')"
  [[ "$identity" =~ ^[0-9A-F]{40}$ ]] && grep -Fxq "$identity" "$work/hashes" ||
    fail 'No matching Developer ID Application identity with a private key.'
  echo "The signed DMG will be submitted to Apple using Keychain profile $profile."
fi

# Build and stage this run's Release app directly. Strip debug symbols before
# signing to keep local source and build paths out of the executable.
xcodegen generate --quiet
derived="$root/build-release"
xcodebuild -project PointLoom.xcodeproj -scheme PointLoom -configuration Release \
  -derivedDataPath "$derived" -destination 'platform=macOS,arch=arm64' \
  DEPLOYMENT_POSTPROCESSING=YES STRIP_INSTALLED_PRODUCT=YES STRIP_STYLE=debugging -quiet build
mkdir -p "$work/app"
app="$work/app/PointLoom.app"
ditto "$derived/Build/Products/Release/PointLoom.app" "$app"
executable="$app/Contents/MacOS/PointLoom"
[[ -x "$executable" ]] || fail 'Missing PointLoom executable.'
if LC_ALL=C grep -aFq -e "$root/" -e '/Users/' "$executable"; then
  fail 'Local paths remain in the executable.'
fi
if LC_ALL=C grep -aFq 'Measure File Switching' "$executable"; then
  fail 'Debug menu found in the Release executable.'
fi
plist="$app/Contents/Info.plist"
version="$(plutil -extract CFBundleShortVersionString raw -o - "$plist")"
bundle="$(plutil -extract CFBundleIdentifier raw -o - "$plist")"
[[ "$version" =~ ^[0-9]+([.][0-9]+){0,2}$ ]] || fail "Unexpected version $version."
[[ "$bundle" == io.github.hyperlambdax.pointloom ]] || fail "Unexpected bundle $bundle."
xcrun lipo "$executable" -verify_arch arm64
for notice in LICENSE.txt ThirdPartyNotices.txt; do
  [[ -s "$app/Contents/Resources/$notice" ]] || fail "Missing $notice."
done
base="PointLoom-$version-macOS-arm64"
if [[ "$mode" == notarize ]]; then
  # The current app links its native libraries statically. If frameworks or
  # helpers are embedded later, sign those first, then sign the app.
  codesign --force --sign "$identity" --timestamp --options runtime "$app"
else
  # Only the release workflow builds images named for publishing.
  [[ "$mode" == release ]] || base="$base-adhoc"
  codesign --force --sign - --options runtime "$app"
fi
codesign --verify --deep --strict --verbose=2 "$app"

# Use our own mount path so another open PointLoom image cannot be affected.
# A fresh HFS+ volume supplies the stable catalog IDs used by the Finder alias.
rw="$work/staging.dmg"
name="$base.dmg"
image="$work/$name"
kb="$(du -sk "$app" | awk '{print $1}')"
size_mb=$((kb * 2 / 1024 + 64))
hdiutil create -size "${size_mb}m" -volname "$volume" -fs HFS+ -type UDIF "$rw"
attach_image() {
  mkdir -p "$mount"
  hdiutil attach -nobrowse -noautoopen -mountpoint "$mount" "$1" "$2" >/dev/null
  attached=yes
}
attach_image -readwrite "$rw"
ditto "$app" "$mount/PointLoom.app"
ln -s /Applications "$mount/Applications"
cp "$tiff" "$mount/.background.tiff"
layout_tool write "$mount"
# macOS may log file events on the writable volume. The log is not part of
# the image.
rm -rf "$mount/.fseventsd"
detach_image || fail 'Cannot detach staging image.'
hdiutil convert "$rw" -format UDZO -imagekey zlib-level=9 -o "$image"

if [[ "$mode" == notarize ]]; then
  codesign --sign "$identity" --identifier "$bundle.dmg" --timestamp "$image"
  codesign --verify --strict "$image"
  answer="$work/submission.plist"
  rc=0
  xcrun notarytool submit "$image" --keychain-profile "$profile" --wait \
    --output-format plist > "$answer" || rc=$?
  status="$(plutil -extract status raw -o - "$answer" 2>/dev/null || true)"
  job="$(plutil -extract id raw -o - "$answer" 2>/dev/null || true)"
  printf 'Notary  %s  %s\n' "$job" "$status"
  if [[ "$rc" != 0 || "$status" != Accepted ]]; then
    if [[ -n "$job" ]]; then
      printf 'Inspect with xcrun notarytool log %q --keychain-profile %q\n' "$job" "$profile" >&2
    else
      cat "$answer" >&2
    fi
    fail 'Notarization did not succeed. No new release exported.'
  fi
  xcrun stapler staple "$image"
  xcrun stapler validate "$image"
  codesign --verify --strict "$image"
fi

# Re-open the final image, including after signing. Check the actual payload.
hdiutil verify "$image"
attach_image -readonly "$image"
entries="$(ls -A "$mount" | LC_ALL=C sort | tr '\n' ' ')"
[[ "$entries" == ".DS_Store .background.tiff Applications PointLoom.app " ]] ||
  fail "Unexpected entries in the image: $entries"
[[ -L "$mount/Applications" && "$(readlink "$mount/Applications")" == /Applications ]] ||
  fail 'Applications must be a symlink to /Applications.'
cmp "$tiff" "$mount/.background.tiff"
layout_tool verify "$mount"
cmp "$executable" "$mount/PointLoom.app/Contents/MacOS/PointLoom"
codesign --verify --deep --strict "$mount/PointLoom.app"
detach_image || fail 'Cannot detach verification image.'
( cd "$work" && shasum -a 256 "$name" > "$name.sha256" && shasum -a 256 -c "$name.sha256" )
mv -f "$image" "$out/$name"
mv -f "$image.sha256" "$out/$name.sha256"
printf '\n%s\n%s\n' "$out/$name" "$out/$name.sha256"
if [[ "$mode" == adhoc ]]; then
  echo 'Local test image. Ad hoc signature, no Apple notarization.'
elif [[ "$mode" == release ]]; then
  echo 'Release image. Ad hoc signature, no Apple notarization.'
else
  echo 'Signed and notarized. Check the Finder window on another Mac before publishing.'
fi
