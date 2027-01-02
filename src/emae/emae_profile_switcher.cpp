// SPDX-FileCopyrightText: Copyright 2027 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later
#include "common/android/emae_profile_switcher.h"

#include <sstream>

#include "common/logging.h"

namespace EMAE {

ProfileSwitcher::ProfileSwitcher() {
    last_transition_ = std::chrono::steady_clock::now();
    transition_window_start_ = last_transition_;
    LOG_INFO(Common, "[EMAE-PROFILE] initialized profile=Throughput");
}

void ProfileSwitcher::Update(const Common::Android::X7Pro::Evidence& perf) {
    const auto now = std::chrono::steady_clock::now();

    // Track transitions per minute for anti-oscillation
    const auto window_elapsed = std::chrono::duration_cast<std::chrono::seconds>(
        now - transition_window_start_).count();
    if (window_elapsed >= 60) {
        transitions_this_minute_ = 0;
        transition_window_start_ = now;
    }

    const bool can_transition = transitions_this_minute_ < kMaxTransitionsPerMinute;

    // Throughput → FrametimeLock: p99 > 40ms for > 10s
    if (current_ == Profile::Throughput && perf.real_p99 > kThroughputToFrametimeLockP99) {
        if (degradation_start_.time_since_epoch().count() == 0) {
            degradation_start_ = now;
            return;
        }
        const auto elapsed = std::chrono::duration_cast<std::chrono::seconds>(
            now - degradation_start_).count();
        if (elapsed >= kDegradationDurationS && can_transition) {
            current_ = Profile::FrametimeLock;
            ++transitions_this_minute_;
            last_transition_ = now;
            degradation_start_ = {};
            recovery_start_ = {};
            LOG_INFO(Common,
                "[EMAE-PROFILE] switch Throughput -> FrametimeLock reason=p99_degradation p99={:.1f}ms elapsed={}s",
                perf.real_p99, elapsed);
        }
    } else {
        degradation_start_ = {};
    }

    // FrametimeLock → Throughput: p99 < 28ms for > 30s
    if (current_ == Profile::FrametimeLock && perf.real_p99 < kFrametimeLockToThroughputP99) {
        if (recovery_start_.time_since_epoch().count() == 0) {
            recovery_start_ = now;
            return;
        }
        const auto elapsed = std::chrono::duration_cast<std::chrono::seconds>(
            now - recovery_start_).count();
        if (elapsed >= kRecoveryDurationS && can_transition) {
            current_ = Profile::Throughput;
            ++transitions_this_minute_;
            last_transition_ = now;
            degradation_start_ = {};
            recovery_start_ = {};
            LOG_INFO(Common,
                "[EMAE-PROFILE] switch FrametimeLock -> Throughput reason=recovery p99={:.1f}ms elapsed={}s",
                perf.real_p99, elapsed);
        }
    } else {
        recovery_start_ = {};
    }
}

void ProfileSwitcher::SetProfile(Profile p) {
    if (p != current_) {
        LOG_INFO(Common, "[EMAE-PROFILE] manual set {} -> {}",
                 current_ == Profile::Throughput ? "Throughput" : "FrametimeLock",
                 p == Profile::Throughput ? "Throughput" : "FrametimeLock");
        current_ = p;
        ++transitions_this_minute_;
        last_transition_ = std::chrono::steady_clock::now();
        degradation_start_ = {};
        recovery_start_ = {};
    }
}

std::string ProfileSwitcher::Diagnostics() const {
    std::ostringstream out;
    out << "EMAE Profile: " << (current_ == Profile::Throughput ? "Throughput" : "FrametimeLock")
        << " transitions/min=" << transitions_this_minute_
        << " last_switch=" << std::chrono::duration_cast<std::chrono::seconds>(
            std::chrono::steady_clock::now() - last_transition_).count() << "s ago";
    return out.str();
}

} // namespace EMAE
