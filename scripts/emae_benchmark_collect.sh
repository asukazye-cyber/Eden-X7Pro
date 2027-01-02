#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# EMAE Benchmark Collection Script
# Collects performance metrics during a gaming session and outputs CSV.
#
# Usage:
#   bash scripts/emae_benchmark_collect.sh [session_label]
#
# Prerequisites:
#   - Eden Mali X7 Pro APK installed and running
#   - ADB connected
#   - "Detailed Performance Overlay" enabled in Eden settings
#
# Output: benchmarks/emae_session_<label>_<timestamp>.csv

set -euo pipefail

script_dir="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
repo_dir="$(cd -- "${script_dir}/.." && pwd)"
bench_dir="${repo_dir}/benchmarks"
mkdir -p "${bench_dir}"

label="${1:-benchmark}"
timestamp="$(date +%Y%m%d_%H%M%S)"
output_file="${bench_dir}/emae_session_${label}_${timestamp}.csv"
log_file="/tmp/emae_log_${timestamp}.txt"

echo "=== EMAE Benchmark Collection ==="
echo "Session label: ${label}"
echo "Output: ${output_file}"
echo "Duration: 5 minutes (or press Ctrl+C to stop early)"
echo ""

# Clear logcat
adb logcat -c 2>/dev/null || true

# Start collection in background
echo "Collecting logs for 5 minutes..."
timeout 300 adb logcat 2>/dev/null | grep -E "X7PRO-B19|EMAE" > "${log_file}" &
log_pid=$!

# Wait for collection to finish
wait $log_pid 2>/dev/null || true

echo "Log collection complete. Parsing..."

# Parse log into CSV
python3 "${script_dir}/emae_parse_log.py" "${log_file}" > "${output_file}"

line_count=$(wc -l < "${output_file}")
echo ""
echo "=== Results ==="
echo "CSV written: ${output_file}"
echo "Data rows: $((line_count - 1))"
echo ""
echo "First 5 rows:"
head -6 "${output_file}"
echo ""
echo "Summary:"
tail -1 "${output_file}"

# Cleanup temp log
rm -f "${log_file}"
