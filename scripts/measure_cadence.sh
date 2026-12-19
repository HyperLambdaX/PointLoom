#!/usr/bin/env bash
# Fixed-interval switching (docs/perf.md, "Fixed-interval switching"): for
# each format and interval, starts one measuring instance of a Release
# measurement build (DEBUG compilation condition, see -a below) with
# `-PointLoomBench cadence`, waits for it to quit and checks that no
# PointLoom process is left before the next one. The instance switches back
# and forth between two ready 8.5M-point files at a strict interval and logs
# every switch. Writes each instance's log, one CSV with every switch, and a
# summary table.
#
# Usage: scripts/measure_cadence.sh [-a APP] [-g PCDGEN] [-d DATA_DIR] [-o OUT_DIR]
#                                   [-f "las pcd"] [-i "110 165 320"] [-n SAMPLES] [-w WxH]
#   -a  PointLoom.app of the measurement build
#       (default: <repo>/build-xcode-release/Build/Products/Release/PointLoom.app)
#       Build it with: xcodebuild -project PointLoom.xcodeproj -scheme PointLoom
#       -configuration Release -derivedDataPath build-xcode-release
#       SWIFT_ACTIVE_COMPILATION_CONDITIONS=DEBUG CODE_SIGNING_ALLOWED=NO build
#   -g  pcdgen, only needed when DATA_DIR has no files yet (default: <repo>/build/Core/pcdgen)
#   -d  test data; use empty folders or complete sets (default: $TMPDIR/pointloom-cadence-data):
#       las/1..7.las  LAS 1.2 point format 3, 8.5M points (RGB, intensity, classification)
#       pcd/1..7.pcd  binary PCD x y z intensity rgb label, the same points
#       (2..7 are hard links to 1, as in the M6 E1 measurement)
#   -o  results (default: $TMPDIR/pointloom-cadence-<date-time>)
#   -f  formats, -i  intervals in ms, -n  valid switches wanted per run (default 100)
#   -w  window content size in points (default 1280x1350)
#
# Keep the window unobstructed and the Mac on power while it runs; the
# measuring window floats above other windows. For manual checks open the
# App normally (no -n), which reuses a running instance.
set -euo pipefail
set -f  # Split the format and interval lists without expanding globs.

repo="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
tmp="${TMPDIR:-/tmp}"
app="${repo}/build-xcode-release/Build/Products/Release/PointLoom.app"
pcdgen="${repo}/build/Core/pcdgen"
data="${tmp%/}/pointloom-cadence-data"
out="${tmp%/}/pointloom-cadence-$(date +%Y%m%d-%H%M%S)"
formats="las pcd"
intervals="110 165 320"
samples=100
window="1280x1350"

while getopts "a:g:d:o:f:i:n:w:h" opt; do
  case "${opt}" in
    a) app="${OPTARG}" ;;
    g) pcdgen="${OPTARG}" ;;
    d) data="${OPTARG}" ;;
    o) out="${OPTARG}" ;;
    f) formats="${OPTARG}" ;;
    i) intervals="${OPTARG}" ;;
    n) samples="${OPTARG}" ;;
    w) window="${OPTARG}" ;;
    *) sed -n '2,/^set -euo/p' "${BASH_SOURCE[0]}" | sed '$d; s/^# \{0,1\}//'; exit 2 ;;
  esac
done

running() { pgrep -x PointLoom > /dev/null 2>&1; }

if [[ ! -x "${app}/Contents/MacOS/PointLoom" ]]; then
  echo "measure_cadence: no App at ${app} (build the measurement build first, see -h)" >&2
  exit 2
fi
if running; then
  echo "measure_cadence: quit PointLoom first; running instances:" >&2
  pgrep -lx PointLoom >&2
  exit 3
fi

mkdir -p "${data}" "${out}"
data="$(cd "${data}" && pwd)"
out="$(cd "${out}" && pwd)"

# Generate privately, then link without replacing anything in the data folder.
generate_set() (
  staging="$(mktemp -d "${dir}/.cadence.XXXXXXXX")"
  trap 'rm -f "${staging}/1.${fmt}"; rmdir "${staging}"' EXIT
  "${pcdgen}" "${staging}/1.${fmt}" 8500000 "$@"
  for i in 1 2 3 4 5 6 7; do
    ln "${staging}/1.${fmt}" "${dir}/${i}.${fmt}"
  done
)

for fmt in ${formats}; do
  case "${fmt}" in
    las) args=(las --pf 3 --minor 2) ;;
    pcd) args=(binary xyzirgbl) ;;
    *) echo "measure_cadence: unknown format ${fmt}" >&2; exit 2 ;;
  esac
  dir="${data}/${fmt}"
  mkdir -p "${dir}"
  # The App scans recursively. Only the seven expected paths may contribute
  # clouds, even when logs or results are stored below the input folder.
  cloud_count="$(find -H "${dir}" -mindepth 1 -name '.*' -prune -o \
    \( -iname '*.las' -o -iname '*.laz' -o -iname '*.pcd' \) -print0 | LC_ALL=C tr -cd '\000' | wc -c)"
  if (( cloud_count > 7 )); then
    echo "measure_cadence: extra clouds in ${dir}; use a dedicated data folder" >&2
    exit 2
  fi
  if (( cloud_count > 0 )); then
    for i in 1 2 3 4 5 6 7; do
      if [[ ! -f "${dir}/${i}.${fmt}" ]]; then
        echo "measure_cadence: incomplete set in ${dir}; use an empty data folder or supply 1–7.${fmt}" >&2
        exit 2
      fi
    done
    continue
  fi
  if [[ ! -x "${pcdgen}" ]]; then
    echo "measure_cadence: ${dir} is missing and there is no pcdgen at ${pcdgen}" >&2
    exit 2
  fi
  generate_set "${args[@]}"
done

# The conditions, next to the results.
{
  echo "date: $(date '+%Y-%m-%d %H:%M:%S %z')"
  echo "commit: $(git -C "${repo}" rev-parse --short HEAD 2>/dev/null || echo unknown)$(git -C "${repo}" diff --quiet HEAD 2>/dev/null || echo ' (uncommitted changes)')"
  echo "app built: $(stat -f '%Sm' "${app}/Contents/MacOS/PointLoom")"
  echo "machine: $(sysctl -n hw.model) · $(sysctl -n machdep.cpu.brand_string) · $(( $(sysctl -n hw.memsize) / 1073741824 )) GB"
  echo "macOS: $(sw_vers -productVersion) ($(sw_vers -buildVersion))"
  echo "power: $(pmset -g batt | head -1 | sed "s/Now drawing from //; s/'//g")"
  system_profiler SPDisplaysDataType 2>/dev/null \
    | awk '/^        [^ ].*:$/ { name = $0; sub(/^ +/, "", name); sub(/:$/, "", name) }
           /Resolution:/ { sub(/^ +/, ""); print "display: " name " · " $0 }'
  echo "window: ${window} pt · formats: ${formats} · intervals: ${intervals} ms · ${samples} valid switches wanted"
} > "${out}/conditions.txt"
cat "${out}/conditions.txt"

csv="${out}/cadence.csv"
summary="${out}/summary.md"
: > "${csv}"
{
  echo "| Format | Interval | Valid / left out | p50 / p95 / max (ms) | ≥ 50 ms | of which GPU busy | Actual interval p50 / p95 (ms) |"
  echo "|---|---:|---|---|---:|---:|---|"
} > "${summary}"
details=""

for fmt in ${formats}; do
  for ms in ${intervals}; do
    log="${out}/${fmt}-${ms}.txt"
    echo "$(date +%T) ${fmt} ${ms} ms"
    open -n -W -a "${app}" --stdout "${log}" --stderr "${out}/${fmt}-${ms}.stderr.txt" --args \
      -PointLoomOpen "${data}/${fmt}" -PointLoomBench cadence -PointLoomBenchInterval "${ms}" \
      -PointLoomBenchSamples "${samples}" -PointLoomBenchWindow "${window}" -PointLoomBenchQuit YES
    for _ in 1 2 3 4 5 6 7 8 9 10; do running || break; sleep 1; done
    if running; then
      echo "measure_cadence: a PointLoom instance is still running after ${fmt} ${ms} ms:" >&2
      pgrep -lx PointLoom >&2
      exit 3
    fi
    line="$(grep '^summary,' "${log}" || true)"
    if [[ -z "${line}" ]]; then
      echo "| ${fmt} | ${ms} ms | no result (see ${fmt}-${ms}.txt) | | | | |" >> "${summary}"
      continue
    fi
    sed -n '/^Fixed-interval/,/^summary,/p' "${log}" | sed '$d'
    # The run's CSV rows, with the format in front (the header once).
    awk -v fmt="${fmt}" -v header="$([[ -s "${csv}" ]] && echo 0 || echo 1)" '
      /^n,kind,/ { body = 1; if (header == 1) print "format," $0; next }
      body { print fmt "," $0 }' "${log}" >> "${csv}"
    echo "${line}" | awk -F, -v fmt="${fmt}" '
      { for (i = 2; i <= NF; i++) { split($i, kv, "="); v[kv[1]] = kv[2] } }
      END {
        left = v["warm_up"] " warm-up"
        if (v["miss"] > 0) left = left ", " v["miss"] " misses"
        if (v["not_on_screen"] > 0) left = left ", " v["not_on_screen"] " not on screen"
        if (v["no_sample"] > 0) left = left ", " v["no_sample"] " without a sample"
        if (v["missed_deadline"] > 0) left = left ", " v["missed_deadline"] " missed deadlines"
        short = (v["valid"] < v["wanted"]) ? " (" v["wanted"] - v["valid"] " short)" : ""
        printf "| %s | %s ms | %s%s / %s | %s / %s / %s | %s | %s | %s / %s |\n", toupper(fmt), v["interval_ms"],
          v["valid"], short, left, v["p50"], v["p95"], v["max"], v["over_50"], v["over_50_in_flight"],
          v["interval_p50"], v["interval_p95"]
      }' >> "${summary}"
    details="${details}"$'\n'"${fmt} ${ms} ms:"$'\n'"$(sed -n '/^By the frame before/,/^summary,/p' "${log}" | sed '1d; $d')"
  done
done

{
  echo
  echo "By the frame before the switch (full redraw or budget frame, GPU frames in flight or not):"
  echo "${details}"
} >> "${summary}"
echo
cat "${summary}"
echo
echo "Results: ${out} (summary.md, cadence.csv, one log per run, conditions.txt)"
