#!/bin/bash
# Runs the scripted gameplay scene once and prints mean fps and CPU for seconds 84 to 124.
# Usage: tools/ab.sh <THAW_SPIN mask> [extra thaw.exe arguments]
cd "$(dirname "$0")/../out/build/win-amd64/Release" || exit 1
mask=$1; shift
s=""; for t in $(seq 8 4 104); do s="$s$t:a,"; done
export THAW_PAD_SCRIPT="${s%,}" THAW_SPIN=$mask
(./thaw.exe --hid.sdl.background_events=true "$@" >/dev/null 2>&1 &)
sleep 127; taskkill //F //IM thaw.exe >/dev/null 2>&1; sleep 2
f=$(ls -t logs/perf_*.csv | head -1)
awk -F, -v m="$mask" 'NR>1 && $2>=84 && $2<=124 {n++; fps+=$3; cpu+=$9; if($6>mx)mx=$6; o+=$7}
  END {printf "spin=%s fps=%.1f cpu=%.0f%% worst=%.0fms over33=%d (%s)\n", m, fps/n, cpu/n, mx, o, FILENAME}' "$f"
