// SPDX-FileCopyrightText: Copyright 2027 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <chrono>
#include <string>

#include "common/android/emae_governor.h"
#include "common/android/x7pro_governor.h"

namespace EMAE {

/// Automatically switches between Throughput and FrametimeLock profiles
/// based on frametime evidence, with hysteresis to prevent oscillation.
///
/// Throughput (Pokémon):
///   - GPU async: ON, Pipeline workers: 4, FG: ON
///   - Target: maximize FPS (30-40 FPS real)
///   - Switches to FrametimeLock if p99 > 40ms for > 10s
///
/// FrametimeLock (NieR: Automata):
///   - GPU async: OFF, Pipeline workers: 2, FG: CONSTRAINED
///   - Target: keep p99 < 33ms even if FPS drops
///   - Switches to Throughput if p99 < 28ms for > 30s
///
/// Anti-oscillation: max 2 transitions per minute (hysteresis timer).
class ProfileSwitcher {
public:
    ProfileSwitcher();

    /// Called once per real frame from Composite().
    /// Updates internal state and potentially switches profile.
    void Update(const Common::Android::X7Pro::Evidence& perf);

    /// Returns the current profile. The CausalGovernor uses this to adjust decisions.
    Profile Current() const { return current_; }

    /// Manually set profile (overrides automatic switching temporarily).
    void SetProfile(Profile p);

    /// Returns a human-readable diagnostic string.
    std::string Diagnostics() const;

private:
    Profile current_{Profile::Throughput};
    std::chrono::steady_clock::time_point degradation_start_{};
    std::chrono::steady_clock::time_point recovery_start_{};
    std::chrono::steady_clock::time_point last_transition_{};
    int transitions_this_minute_{0};
    std::chrono::steady_clock::time_point transition_window_start_{};

    static constexpr float kThroughputToFrametimeLockP99 = 40.0f;  // ms
    static constexpr float kFrametimeLockToThroughputP99 = 28.0f;  // ms
    static constexpr int kDegradationDurationS = 10;
    static constexpr int kRecoveryDurationS = 30;
    static constexpr int kMaxTransitionsPerMinute = 2;
};

} // namespace EMAE
