// SPDX-FileCopyrightText: Copyright 2027 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <chrono>
#include <string>

#include "common/android/emae_thermal.h"
#include "common/android/x7pro_governor.h"

namespace EMAE {

/// Frame generation profile, selectable by user or automatic switcher.
enum class Profile : int { Throughput = 0, FrametimeLock = 1 };

/// Action the governor can request.
enum class Action : int {
    None = 0,
    ReduceResolution = 1,
    SuspendFG = 2,
    DownshiftProfile = 3
};

/// Result of a governor decision.
struct Decision {
    bool admit_fg{true};
    Action action{Action::None};
    Profile target_profile{Profile::Throughput};
    float confidence{0.5f};       ///< 0.0-1.0, higher = more evidence for the decision
    Thermal::GovernorMode mode{Thermal::GovernorMode::ThermalOnly};
};

/// Causal governor that combines thermal evidence with frametime metrics
/// from the BUILD19 telemetry system.
///
/// Three operating modes:
/// - Full:        Uses thermal + CPU clock + GPU clock + frametime
/// - Degraded:    Uses thermal + available clock + frametime
/// - ThermalOnly: Uses thermal + frametime Samples<300> only (safe fallback)
///
/// Safety invariants:
/// - If thermal data is unavailable (status < 0), NEVER takes aggressive action
/// - Automatic rollback if p99 degrades >15% for 30s after an action
/// - Automatic rollback if T > 42°C for 60s
class CausalGovernor {
public:
    explicit CausalGovernor(Thermal::GovernorMode mode);

    /// Main decision function. Called once per real frame from Composite().
    /// thermal: current thermal/clock sample from EMAE::Thermal::Sampler
    /// perf:    BUILD19 performance evidence (p99, fps, etc.)
    Decision Decide(const Thermal::Sample& thermal, const Common::Android::X7Pro::Evidence& perf);

    /// Check if the last action should be rolled back.
    /// Called once per frame after Decide().
    void RollbackIfDegraded(const Common::Android::X7Pro::Evidence& perf);

    Thermal::GovernorMode Mode() const { return mode_; }
    Profile CurrentProfile() const { return current_profile_; }
    Action LastAction() const { return last_action_; }

    /// Returns a human-readable diagnostic string for the performance overlay.
    std::string Diagnostics() const;

private:
    Decision DecideFull(const Thermal::Sample& thermal, const Common::Android::X7Pro::Evidence& perf);
    Decision DecideDegraded(const Thermal::Sample& thermal, const Common::Android::X7Pro::Evidence& perf);
    Decision DecideThermalOnly(const Thermal::Sample& thermal, const Common::Android::X7Pro::Evidence& perf);
    Decision ConservativeDefault();

    Thermal::GovernorMode mode_;
    Profile current_profile_{Profile::Throughput};
    Action last_action_{Action::None};
    float baseline_p99_{0.0f};          ///< p99 before last action, for rollback detection
    std::chrono::steady_clock::time_point last_action_time_{};
    std::chrono::steady_clock::time_point degradation_start_{};
    std::chrono::steady_clock::time_point overheating_start_{};
    bool waiting_for_baseline_{true};
    int decisions_since_action_{0};
};

} // namespace EMAE
