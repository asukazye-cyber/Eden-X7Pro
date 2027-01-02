#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# EMAE Apply Script — applies all EMAE modules to an Eden checkout
# after the standard 0003→0007→0009 chain.
#
# Usage: bash scripts/apply_emae.sh <eden_checkout_path>
#
# This script:
# 1. Validates the Eden checkout
# 2. Copies EMAE source files to the correct locations
# 3. Applies CMake integration (adds new files to build)
# 4. Validates that all files are in place

set -euo pipefail

eden_dir="${1:?Pass the path to an Eden checkout.}"
script_dir="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
repo_dir="$(cd -- "${script_dir}/.." && pwd)"

# Validate Eden checkout
if [[ ! -d "$eden_dir/src/android" || ! -f "$eden_dir/CMakeLists.txt" ]]; then
  echo "The target is not a complete Eden Android checkout: $eden_dir" >&2
  exit 1
fi

# Verify that BUILD19 patches are already applied
if ! grep -q "x7pro_telemetry" "$eden_dir/src/common/CMakeLists.txt" 2>/dev/null; then
  echo "ERROR: BUILD19 telemetry not found in CMakeLists.txt." >&2
  echo "Apply patches 0003→0007→0009 first." >&2
  exit 1
fi

echo "=== Applying EMAE (Eden-Mali Adaptive Engine) ==="

# 1. Copy EMAE source files to common/android/
emae_files=(
  "emae_thermal.h"
  "emae_thermal.cpp"
  "emae_governor.h"
  "emae_governor.cpp"
  "emae_profile_switcher.h"
  "emae_profile_switcher.cpp"
)

for f in "${emae_files[@]}"; do
  src="${repo_dir}/src/emae/${f}"
  dst="${eden_dir}/src/common/android/${f}"
  if [[ ! -f "$src" ]]; then
    echo "ERROR: Missing EMAE source file: $src" >&2
    exit 1
  fi
  cp "$src" "$dst"
  echo "  ✓ Copied $f"
done

# 2. Add EMAE files to CMakeLists.txt (if not already present)
cmake_file="$eden_dir/src/common/CMakeLists.txt"
if ! grep -q "emae_thermal" "$cmake_file"; then
  # Add after x7pro_telemetry.cpp
  sed -i '/android\/x7pro_telemetry.cpp/a\        android/emae_thermal.h\n        android/emae_thermal.cpp\n        android/emae_governor.h\n        android/emae_governor.cpp\n        android/emae_profile_switcher.h\n        android/emae_profile_switcher.cpp' "$cmake_file"
  echo "  ✓ Updated CMakeLists.txt with EMAE modules"
else
  echo "  ✓ CMakeLists.txt already contains EMAE modules"
fi

# 3. Validate files are in place
for f in "${emae_files[@]}"; do
  dst="${eden_dir}/src/common/android/${f}"
  if [[ ! -s "$dst" ]]; then
    echo "ERROR: File not found or empty after copy: $dst" >&2
    exit 1
  fi
done

echo ""
echo "EMAE applied successfully."
echo "  - 6 source files copied to src/common/android/"
echo "  - CMakeLists.txt updated"
echo ""
echo "To verify on device after build:"
echo "  adb logcat | grep EMAE"
echo ""
echo "To run bring-up check:"
echo "  adb push scripts/emae_bringup_check.sh /data/local/tmp/"
echo "  adb shell /data/local/tmp/emae_bringup_check.sh"
