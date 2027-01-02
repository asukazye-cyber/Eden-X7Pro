// SPDX-FileCopyrightText: Copyright 2027 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <atomic>
#include <cstdint>
#include <string>
#include <string_view>

namespace EMAE::Thermal {

/// Operating mode determined by bring-up check.
/// - Full:        GPU clock + CPU clock + thermal all accessible
/// - Degraded:    Only one clock accessible + thermal
/// - ThermalOnly: No clocks accessible (SELinux blocks cpufreq/dumpsys gpu)
enum class GovernorMode : int { Full = 0, Degraded = 1, ThermalOnly = 2 };

/// A single thermal/clock sample. Fields marked optional are 0.0 / false
/// when the corresponding sysfs or dumpsys path returns Permission denied.
struct Sample {
    int status{-1};              ///< AThermalStatus: 0=light,1=moderate,2=severe,3=critical; -1=unknown
    float cpu_clock_mhz{0.0f};   ///< 0.0 if not accessible
    float gpu_clock_mhz{0.0f};   ///< 0.0 if not accessible
    float skin_temp_c{0.0f};     ///< 0.0 if not accessible
    int64_t timestamp_ns{0};
    bool cpu_clock_valid{false};
    bool gpu_clock_valid{false};
    bool thermal_valid{false};
};

/// Reads thermal and clock information from Android APIs and sysfs.
/// All reads are safe against Permission denied / ENOENT — the corresponding
/// _valid flag is set to false and the value stays at 0.0.
class Sampler {
public:
    explicit Sampler(GovernorMode mode);
    ~Sampler();

    /// Start listening for thermal callbacks (AThermal_registerThermalStatusListener).
    /// If AThermal is not available, thermal_valid will remain false but the
    /// sampler does not crash.
    void Start();
    void Stop();

    /// Returns the most recent sample. Thread-safe.
    Sample Current() const;

    GovernorMode Mode() const { return mode_; }

    /// Heuristic: thermal >= moderate AND (cpu_clock dropped >20% from baseline
    /// OR thermal >= severe). Always returns false in ThermalOnly mode when
    /// thermal_valid is false (conservative: no action without evidence).
    bool IsThrottling() const;

    /// Returns a human-readable diagnostic string for the performance overlay.
    std::string Diagnostics() const;

private:
    void ReadCpuClock();
    void ReadGpuClock();
    void ReadSkinTemp();
    void UpdateTimestamp();

    GovernorMode mode_;
    std::atomic<Sample> sample_{};
    float cpu_baseline_mhz_{0.0f};
    bool baseline_captured_{false};

    // AThermal handles (loaded via dlsym)
    void* thermal_lib_{nullptr};
    void* thermal_manager_{nullptr};
    using StatusCallback = void (*)(void*, int);
    using AcquireManager = void* (*)();
    using GetCurrentStatus = int (*)(void*);
    using RegisterListener = int (*)(void*, StatusCallback, void*);
    using UnregisterListener = int (*)(void*, StatusCallback, void*);
    using ReleaseManager = void (*)(void*);
    AcquireManager acquire_fn_{nullptr};
    GetCurrentStatus get_status_fn_{nullptr};
    RegisterListener register_fn_{nullptr};
    UnregisterListener unregister_fn_{nullptr};
    ReleaseManager release_fn_{nullptr};
};

/// Set the governor mode (called at startup from JNI after bring-up check).
void SetGovernorMode(GovernorMode mode);
GovernorMode GetGovernorMode();

/// Convenience: returns the global sampler instance.
Sampler& GlobalSampler();

} // namespace EMAE::Thermal
