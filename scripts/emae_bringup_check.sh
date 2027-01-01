#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
#
# EMAE Bring-up Validation Script for POCO X7 Pro (2412DPC0AG)
# Validates hardware detection, GPU clock accessibility, thermal status,
# and cpufreq access without requiring root.
#
# Usage:
#   adb push scripts/emae_bringup_check.sh /data/local/tmp/
#   adb shell chmod +x /data/local/tmp/emae_bringup_check.sh
#   adb shell /data/local/tmp/emae_bringup_check.sh
#
# Or directly via adb shell:
#   adb shell "bash -s" < scripts/emae_bringup_check.sh
#
# Output: JSON with validation results for each component.

set -euo pipefail

# Colors for terminal output (disabled if not a tty)
if [ -t 1 ]; then
    RED='\033[0;31m'
    GREEN='\033[0;32m'
    YELLOW='\033[1;33m'
    NC='\033[0m' # No Color
else
    RED=''
    GREEN=''
    YELLOW=''
    NC=''
fi

log_info() { echo -e "${GREEN}[INFO]${NC} $*"; }
log_warn() { echo -e "${YELLOW}[WARN]${NC} $*"; }
log_error() { echo -e "${RED}[ERROR]${NC} $*"; }

# Initialize JSON output
json_output="{"
json_output+="\"timestamp\":\"$(date -Iseconds)\","
json_output+="\"device\":\"$(getprop ro.product.model 2>/dev/null || echo 'unknown')\","

# ============================================================================
# 1. Device Detection Validation
# ============================================================================
log_info "=== 1. Device Detection Validation ==="

# Check ro.product.model
product_model=$(getprop ro.product.model 2>/dev/null || echo "")
product_brand=$(getprop ro.product.brand 2>/dev/null || echo "")
product_manufacturer=$(getprop ro.product.manufacturer 2>/dev/null || echo "")
soc_model=$(getprop ro.soc.model 2>/dev/null || echo "")
board_platform=$(getprop ro.board.platform 2>/dev/null || echo "")

log_info "ro.product.model: $product_model"
log_info "ro.product.brand: $product_brand"
log_info "ro.soc.model: $soc_model"
log_info "ro.board.platform: $board_platform"

# Check if model matches POCO X7 Pro variants
device_detected=false
if echo "$product_model" | grep -qiE "2412dpc0a|poco x7 pro|x7 pro"; then
    device_detected=true
    log_info "✓ Device model matches POCO X7 Pro"
elif echo "$product_brand" | grep -qi "poco"; then
    device_detected=true
    log_info "✓ Device brand matches POCO"
else
    log_warn "✗ Device model/brand does not match expected POCO X7 Pro identifiers"
fi

json_output+="\"device_detected\":$device_detected,"
json_output+="\"product_model\":\"$product_model\","

# ============================================================================
# 2. GPU Clock Accessibility (dumpsys gpu)
# ============================================================================
log_info ""
log_info "=== 2. GPU Clock Accessibility ==="

gpu_clock_accessible=false
gpu_clock_mhz="null"
gpu_info="unknown"

# Try dumpsys gpu
if gpu_output=$(dumpsys gpu 2>&1); then
    log_info "dumpsys gpu: accessible"
    gpu_info="dumpsys_available"
    
    # Try to extract GPU clock
    if echo "$gpu_output" | grep -qi "frequency\|clock\|mhz"; then
        gpu_clock_mhz=$(echo "$gpu_output" | grep -ioE "[0-9]+ *mhz" | head -1 | grep -oE "[0-9]+")
        if [ -n "$gpu_clock_mhz" ]; then
            gpu_clock_accessible=true
            log_info "✓ GPU clock accessible: ${gpu_clock_mhz} MHz"
        else
            log_warn "dumpsys gpu available but clock not found in output"
            gpu_info="dumpsys_no_clock"
        fi
    else
        log_warn "dumpsys gpu available but no frequency/clock info found"
        gpu_info="dumpsys_no_frequency"
    fi
else
    log_warn "✗ dumpsys gpu: Permission denied or not available"
    gpu_info="permission_denied"
fi

# Alternative: try /sys/class/devfreq for GPU frequency
if [ "$gpu_clock_accessible" = false ]; then
    log_info "Trying /sys/class/devfreq for GPU frequency..."
    for devfreq_path in /sys/class/devfreq/*/cur_freq; do
        if [ -r "$devfreq_path" ]; then
            freq_hz=$(cat "$devfreq_path" 2>/dev/null || echo "")
            if [ -n "$freq_hz" ] && [ "$freq_hz" != "0" ]; then
                gpu_clock_mhz=$((freq_hz / 1000000))
                gpu_clock_accessible=true
                log_info "✓ GPU clock via devfreq: ${gpu_clock_mhz} MHz ($devfreq_path)"
                gpu_info="devfreq"
                break
            fi
        fi
    done
    if [ "$gpu_clock_accessible" = false ]; then
        log_warn "✗ GPU clock not accessible via devfreq either"
    fi
fi

json_output+="\"gpu_clock_accessible\":$gpu_clock_accessible,"
json_output+="\"gpu_clock_mhz\":$gpu_clock_mhz,"
json_output+="\"gpu_info\":\"$gpu_info\","

# ============================================================================
# 3. CPU Frequency Accessibility (cpufreq)
# ============================================================================
log_info ""
log_info "=== 3. CPU Frequency Accessibility ==="

cpu_clock_accessible=false
cpu_clocks_json="["
first_cpu=true

for cpu_path in /sys/devices/system/cpu/cpu[0-9]*/cpufreq/scaling_cur_freq; do
    cpu_num=$(echo "$cpu_path" | grep -oE "cpu[0-9]+" | grep -oE "[0-9]+")
    
    if [ -r "$cpu_path" ]; then
        freq_khz=$(cat "$cpu_path" 2>/dev/null || echo "")
        if [ -n "$freq_khz" ] && [ "$freq_khz" != "0" ]; then
            freq_mhz=$((freq_khz / 1000))
            cpu_clock_accessible=true
            log_info "✓ CPU$cpu_num: ${freq_mhz} MHz"
            
            if [ "$first_cpu" = true ]; then
                first_cpu=false
            else
                cpu_clocks_json+=","
            fi
            cpu_clocks_json+="{\"cpu\":$cpu_num,\"mhz\":$freq_mhz}"
        else
            log_warn "CPU$cpu_num: freq file exists but empty or zero"
        fi
    else
        log_warn "✗ CPU$cpu_num: Permission denied or not accessible"
    fi
done

cpu_clocks_json+="]"

if [ "$cpu_clock_accessible" = false ]; then
    log_warn "✗ No CPU frequencies accessible (SELinux may block cpufreq access)"
    log_info "Fallback: EMAE governor will use thermal status only"
fi

json_output+="\"cpu_clock_accessible\":$cpu_clock_accessible,"
json_output+="\"cpu_clocks\":$cpu_clocks_json,"

# ============================================================================
# 4. Thermal Status Accessibility
# ============================================================================
log_info ""
log_info "=== 4. Thermal Status Accessibility ==="

thermal_accessible=false
thermal_status="unknown"
thermal_status_code=-1

# Try cmd thermalservice (Android 10+)
log_info "Trying 'cmd thermalservice'..."
if thermal_output=$(cmd thermalservice get-status 2>&1); then
    log_info "cmd thermalservice: accessible"
    thermal_status="cmd_thermalservice"
    
    # Parse status (0=light, 1=moderate, 2=severe, 3=critical)
    if echo "$thermal_output" | grep -qE "Status: [0-9]+"; then
        thermal_status_code=$(echo "$thermal_output" | grep -oE "Status: [0-9]+" | grep -oE "[0-9]+")
        thermal_accessible=true
        log_info "✓ Thermal status: $thermal_status_code"
        
        case $thermal_status_code in
            0) log_info "  (Light / Normal)" ;;
            1) log_warn "  (Moderate throttling)" ;;
            2) log_warn "  (Severe throttling)" ;;
            3) log_error "  (Critical throttling)" ;;
        esac
    else
        log_warn "cmd thermalservice available but status not parsed"
        log_info "Output: $thermal_output"
    fi
else
    log_warn "✗ cmd thermalservice: Permission denied or not available"
fi

# Alternative: try /sys/class/thermal
if [ "$thermal_accessible" = false ]; then
    log_info "Trying /sys/class/thermal/thermal_zone*/temp..."
    for thermal_path in /sys/class/thermal/thermal_zone*/temp; do
        if [ -r "$thermal_path" ]; then
            temp_millideg=$(cat "$thermal_path" 2>/dev/null || echo "")
            if [ -n "$temp_millideg" ] && [ "$temp_millideg" != "0" ]; then
                temp_c=$((temp_millideg / 1000))
                thermal_accessible=true
                thermal_status="thermal_zone"
                log_info "✓ Thermal zone temp: ${temp_c}°C ($thermal_path)"
                break
            fi
        fi
    done
    if [ "$thermal_accessible" = false ]; then
        log_warn "✗ Thermal zones not accessible either"
    fi
fi

json_output+="\"thermal_accessible\":$thermal_accessible,"
json_output+="\"thermal_status_code\":$thermal_status_code,"
json_output+="\"thermal_info\":\"$thermal_status\","

# ============================================================================
# 5. Summary and EMAE Governor Mode Recommendation
# ============================================================================
log_info ""
log_info "=== 5. Summary ==="

emae_mode="full"
if [ "$gpu_clock_accessible" = false ] && [ "$cpu_clock_accessible" = false ]; then
    emae_mode="thermal_only"
    log_warn "EMAE governor mode: THERMAL_ONLY (no clock access)"
    log_info "Governor will use AThermal + frametime Samples<300> only"
elif [ "$gpu_clock_accessible" = false ] || [ "$cpu_clock_accessible" = false ]; then
    emae_mode="degraded"
    log_warn "EMAE governor mode: DEGRADED (partial clock access)"
    log_info "Governor will use available clocks + AThermal + frametime"
else
    log_info "✓ EMAE governor mode: FULL (all metrics accessible)"
fi

json_output+="\"emae_governor_mode\":\"$emae_mode\","
json_output+="\"validation_complete\":true}"

log_info ""
log_info "=== JSON Output ==="
echo "$json_output"

# Exit with success if device detected and thermal accessible
if [ "$device_detected" = true ] && [ "$thermal_accessible" = true ]; then
    log_info ""
    log_info "✓ Bring-up validation PASSED"
    exit 0
else
    log_error ""
    log_error "✗ Bring-up validation FAILED"
    log_error "Device detected: $device_detected"
    log_error "Thermal accessible: $thermal_accessible"
    exit 1
fi
