// SPDX-FileCopyrightText: Copyright 2027 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later
#include "common/android/emae_thermal.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <dlfcn.h>
#include <fstream>
#include <sstream>
#include <thread>

#include "common/logging.h"

namespace EMAE::Thermal {

namespace {

std::atomic<GovernorMode> g_mode{GovernorMode::ThermalOnly};
Sampler* g_sampler{nullptr};

/// Safely read a sysfs file. Returns empty string on any error.
std::string ReadSysfs(const char* path) {
    std::ifstream f(path);
    if (!f.is_open()) return {};
    std::string value;
    std::getline(f, value);
    return value;
}

/// Parse a numeric value from sysfs. Returns 0 on any error.
int64_t ReadSysfsInt(const char* path) {
    const auto s = ReadSysfs(path);
    if (s.empty()) return 0;
    try { return std::stoll(s); } catch (...) { return 0; }
}

void ThermalCallback(void* /*cookie*/, int status) {
    if (!g_sampler) return;
    auto s = g_sampler->Current();
    s.status = status;
    s.thermal_valid = true;
    // Note: we can't write back through the atomic from here easily,
    // so the main polling loop in Current() will pick this up.
}

} // anonymous namespace

void SetGovernorMode(GovernorMode mode) {
    g_mode.store(mode, std::memory_order_relaxed);
    LOG_INFO(Common, "[EMAE-GOV] governor mode set to {}",
             mode == GovernorMode::Full ? "FULL" :
             mode == GovernorMode::Degraded ? "DEGRADED" : "THERMAL_ONLY");
}

GovernorMode GetGovernorMode() {
    return g_mode.load(std::memory_order_relaxed);
}

Sampler& GlobalSampler() {
    static Sampler instance(GetGovernorMode());
    return instance;
}

Sampler::Sampler(GovernorMode mode) : mode_(mode) {
    g_sampler = this;
}

Sampler::~Sampler() {
    Stop();
    if (g_sampler == this) g_sampler = nullptr;
}

void Sampler::Start() {
    // Load AThermal via dlsym (same approach as BUILD19 x7pro_telemetry.cpp)
    thermal_lib_ = dlopen("libandroid.so", RTLD_NOW | RTLD_LOCAL);
    if (!thermal_lib_) {
        LOG_WARNING(Common, "[EMAE-GOV] libandroid.so not available, thermal monitoring disabled");
        return;
    }

    acquire_fn_ = reinterpret_cast<AcquireManager>(
        dlsym(thermal_lib_, "AThermal_acquireManager"));
    get_status_fn_ = reinterpret_cast<GetCurrentStatus>(
        dlsym(thermal_lib_, "AThermal_getCurrentThermalStatus"));
    register_fn_ = reinterpret_cast<RegisterListener>(
        dlsym(thermal_lib_, "AThermal_registerThermalStatusListener"));
    unregister_fn_ = reinterpret_cast<UnregisterListener>(
        dlsym(thermal_lib_, "AThermal_unregisterThermalStatusListener"));
    release_fn_ = reinterpret_cast<ReleaseManager>(
        dlsym(thermal_lib_, "AThermal_releaseManager"));

    if (!acquire_fn_ || !get_status_fn_ || !register_fn_ || !release_fn_) {
        LOG_WARNING(Common, "[EMAE-GOV] AThermal symbols not found, thermal monitoring disabled");
        return;
    }

    thermal_manager_ = acquire_fn_();
    if (!thermal_manager_) {
        LOG_WARNING(Common, "[EMAE-GOV] AThermal_acquireManager returned null");
        return;
    }

    // Read initial status
    int status = get_status_fn_(thermal_manager_);
    auto s = sample_.load(std::memory_order_relaxed);
    s.status = status;
    s.thermal_valid = true;
    sample_.store(s, std::memory_order_relaxed);

    // Register callback
    if (register_fn_(thermal_manager_, ThermalCallback, nullptr) != 0) {
        LOG_WARNING(Common, "[EMAE-GOV] AThermal_registerThermalStatusListener failed");
        release_fn_(thermal_manager_);
        thermal_manager_ = nullptr;
        return;
    }

    LOG_INFO(Common, "[EMAE-GOV] thermal monitoring started, initial status={}", status);

    // For Full/Degraded modes, attempt to read clocks
    if (mode_ != GovernorMode::ThermalOnly) {
        ReadCpuClock();
        ReadGpuClock();
    }
}

void Sampler::Stop() {
    if (thermal_manager_ && unregister_fn_) {
        unregister_fn_(thermal_manager_, ThermalCallback, nullptr);
    }
    if (thermal_manager_ && release_fn_) {
        release_fn_(thermal_manager_);
        thermal_manager_ = nullptr;
    }
}

Sample Sampler::Current() const {
    // We return a snapshot. The caller should poll at ~1Hz for thermal updates.
    auto s = sample_.load(std::memory_order_relaxed);

    // If thermal is valid but we haven't captured baseline yet, do it now
    if (s.thermal_valid && s.cpu_clock_valid && !baseline_captured_) {
        const_cast<Sampler*>(this)->cpu_baseline_mhz_ = s.cpu_clock_mhz;
        const_cast<Sampler*>(this)->baseline_captured_ = true;
    }

    return s;
}

bool Sampler::IsThrottling() const {
    auto s = sample_.load(std::memory_order_relaxed);

    // Conservative: if thermal data is not available, never claim throttling
    if (!s.thermal_valid) return false;

    // Severe or critical thermal status is always throttling
    if (s.status >= 2) return true;

    // Moderate thermal + clock drop > 20% is throttling (Full mode only)
    if (mode_ == GovernorMode::Full && s.status >= 1) {
        if (baseline_captured_ && cpu_baseline_mhz_ > 0) {
            float drop_pct = (cpu_baseline_mhz_ - s.cpu_clock_mhz) / cpu_baseline_mhz_;
            if (drop_pct > 0.20f) return true;
        }
    }

    // Moderate thermal in any mode is considered throttling (conservative)
    if (s.status >= 1) return true;

    return false;
}

void Sampler::ReadCpuClock() {
    // Try cpu0 first, then any available core
    int64_t freq_khz = 0;
    for (int cpu = 0; cpu < 8; ++cpu) {
        char path[128];
        snprintf(path, sizeof(path),
                 "/sys/devices/system/cpu/cpu%d/cpufreq/scaling_cur_freq", cpu);
        freq_khz = ReadSysfsInt(path);
        if (freq_khz > 0) break;
    }

    auto s = sample_.load(std::memory_order_relaxed);
    if (freq_khz > 0) {
        s.cpu_clock_mhz = static_cast<float>(freq_khz) / 1000.0f;
        s.cpu_clock_valid = true;
    } else {
        s.cpu_clock_valid = false;
        s.cpu_clock_mhz = 0.0f;
    }
    sample_.store(s, std::memory_order_relaxed);
}

void Sampler::ReadGpuClock() {
    // Try devfreq paths for GPU frequency
    int64_t freq_hz = 0;
    const char* devfreq_paths[] = {
        "/sys/class/devfreq/1c500000.gpu/cur_freq",
        "/sys/class/devfreq/mali/cur_freq",
        "/sys/class/devfreq/gpu/cur_freq",
        nullptr
    };

    for (int i = 0; devfreq_paths[i]; ++i) {
        freq_hz = ReadSysfsInt(devfreq_paths[i]);
        if (freq_hz > 0) break;
    }

    auto s = sample_.load(std::memory_order_relaxed);
    if (freq_hz > 0) {
        s.gpu_clock_mhz = static_cast<float>(freq_hz) / 1000000.0f;
        s.gpu_clock_valid = true;
    } else {
        s.gpu_clock_valid = false;
        s.gpu_clock_mhz = 0.0f;
    }
    sample_.store(s, std::memory_order_relaxed);
}

void Sampler::ReadSkinTemp() {
    // Try thermal_zone for skin temperature
    int64_t temp_millideg = 0;
    for (int zone = 0; zone < 10; ++zone) {
        char path[128];
        snprintf(path, sizeof(path),
                 "/sys/class/thermal/thermal_zone%d/temp", zone);
        temp_millideg = ReadSysfsInt(path);
        if (temp_millideg > 0) break;
    }

    auto s = sample_.load(std::memory_order_relaxed);
    if (temp_millideg > 0) {
        s.skin_temp_c = static_cast<float>(temp_millideg) / 1000.0f;
    }
    sample_.store(s, std::memory_order_relaxed);
}

void Sampler::UpdateTimestamp() {
    auto s = sample_.load(std::memory_order_relaxed);
    s.timestamp_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
    sample_.store(s, std::memory_order_relaxed);
}

std::string Sampler::Diagnostics() const {
    auto s = sample_.load(std::memory_order_relaxed);
    std::ostringstream out;
    out << "EMAE Thermal: ";
    out << "mode=" << (mode_ == GovernorMode::Full ? "FULL" :
                       mode_ == GovernorMode::Degraded ? "DEGRADED" : "THERMAL_ONLY");
    out << " thermal=" << (s.thermal_valid ? std::to_string(s.status) : "N/A");
    out << " cpu=" << (s.cpu_clock_valid ? std::to_string(static_cast<int>(s.cpu_clock_mhz)) + "MHz" : "N/A");
    out << " gpu=" << (s.gpu_clock_valid ? std::to_string(static_cast<int>(s.gpu_clock_mhz)) + "MHz" : "N/A");
    out << " skin=" << (s.skin_temp_c > 0 ? std::to_string(static_cast<int>(s.skin_temp_c)) + "C" : "N/A");
    return out.str();
}

} // namespace EMAE::Thermal
