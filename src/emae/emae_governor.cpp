// SPDX-FileCopyrightText: Copyright 2027 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later
#include "common/android/emae_governor.h"

#include <algorithm>
#include <sstream>

#include "common/logging.h"

namespace EMAE {

namespace {

const char* ActionName(Action a) {
    switch (a) {
    case Action::None: return "None";
    case Action::ReduceResolution: return "ReduceResolution";
    case Action::SuspendFG: return "SuspendFG";
    case Action::DownshiftProfile: return "DownshiftProfile";
    }
    return "Unknown";
}

const char* ProfileName(Profile p) {
    switch (p) {
    case Profile::Throughput: return "Throughput";
    case Profile::FrametimeLock: return "FrametimeLock";
    }
    return "Unknown";
}

} // anonymous namespace

CausalGovernor::CausalGovernor(Thermal::GovernorMode mode) : mode_(mode) {
    LOG_INFO(Common, "[EMAE-GOV] initialized mode={}",
             mode == Thermal::GovernorMode::Full ? "FULL" :
             mode == Thermal::GovernorMode::Degraded ? "DEGRADED" : "THERMAL_ONLY");
}

Decision CausalGovernor::Decide(const Thermal::Sample& thermal, const Common::Android::X7Pro::Evidence& perf) {
    Decision decision;
    decision.mode = mode_;
    decision.target_profile = current_profile_;

    // Safety invariant: if thermal data is unavailable, NEVER take aggressive action
    if (!thermal.thermal_valid) {
        return ConservativeDefault();
    }

    switch (mode_) {
    case Thermal::GovernorMode::Full:
        decision = DecideFull(thermal, perf);
        break;
    case Thermal::GovernorMode::Degraded:
        decision = DecideDegraded(thermal, perf);
        break;
    case Thermal::GovernorMode::ThermalOnly:
    default:
        decision = DecideThermalOnly(thermal, perf);
        break;
    }

    // Track action for rollback
    if (decision.action != last_action_) {
        if (decision.action != Action::None) {
            last_action_time_ = std::chrono::steady_clock::now();
            baseline_p99_ = perf.real_p99;
            waiting_for_baseline_ = true;
            decisions_since_action_ = 0;
            LOG_INFO(Common, "[EMAE-GOV] action={} thermal={} profile={} confidence={:.2f}",
                     ActionName(decision.action), thermal.status,
                     ProfileName(decision.target_profile), decision.confidence);
        }
        last_action_ = decision.action;
    }

    ++decisions_since_action_;
    return decision;
}

Decision CausalGovernor::DecideFull(const Thermal::Sample& thermal, const Common::Android::X7Pro::Evidence& perf) {
    Decision d;
    d.mode = mode_;
    d.target_profile = current_profile_;

    // Critical thermal: suspend FG immediately
    if (thermal.status >= 3) {
        d.admit_fg = false;
        d.action = Action::SuspendFG;
        d.confidence = 0.95f;
        return d;
    }

    // Severe thermal OR clock drop > 30%: reduce resolution + suspend FG
    if (thermal.status >= 2) {
        d.admit_fg = false;
        d.action = Action::ReduceResolution;
        d.confidence = 0.9f;
        return d;
    }

    // Moderate thermal + CPU clock drop > 20%
    if (thermal.status >= 1 && thermal.cpu_clock_valid) {
        // We'd need baseline CPU clock for comparison
        // For now, treat moderate as needing resolution reduction
        d.admit_fg = false;
        d.action = Action::ReduceResolution;
        d.confidence = 0.7f;
        return d;
    }

    // Thermal is OK, check frametime
    if (perf.real_p99 > 50.0) {
        d.admit_fg = false;
        d.action = Action::SuspendFG;
        d.confidence = 0.8f;
    } else if (perf.real_p99 > 40.0) {
        d.admit_fg = false;
        d.action = Action::ReduceResolution;
        d.confidence = 0.7f;
    } else if (perf.real_p99 < 28.0) {
        d.admit_fg = true;
        d.action = Action::None;
        d.confidence = 0.8f;
    } else {
        d.admit_fg = true;
        d.action = Action::None;
        d.confidence = 0.6f;
    }

    return d;
}

Decision CausalGovernor::DecideDegraded(const Thermal::Sample& thermal, const Common::Android::X7Pro::Evidence& perf) {
    Decision d;
    d.mode = mode_;
    d.target_profile = current_profile_;

    // Same as Full but without clock-drop detection
    if (thermal.status >= 3) {
        d.admit_fg = false;
        d.action = Action::SuspendFG;
        d.confidence = 0.9f;
        return d;
    }

    if (thermal.status >= 2) {
        d.admit_fg = false;
        d.action = Action::ReduceResolution;
        d.confidence = 0.85f;
        return d;
    }

    if (thermal.status >= 1) {
        d.admit_fg = false;
        d.action = Action::ReduceResolution;
        d.confidence = 0.7f;
        return d;
    }

    // Thermal OK, use frametime
    if (perf.real_p99 > 50.0) {
        d.admit_fg = false;
        d.action = Action::SuspendFG;
        d.confidence = 0.7f;
    } else if (perf.real_p99 > 40.0) {
        d.admit_fg = false;
        d.action = Action::ReduceResolution;
        d.confidence = 0.6f;
    } else if (perf.real_p99 < 28.0) {
        d.admit_fg = true;
        d.action = Action::None;
        d.confidence = 0.7f;
    } else {
        d.admit_fg = true;
        d.action = Action::None;
        d.confidence = 0.5f;
    }

    return d;
}

Decision CausalGovernor::DecideThermalOnly(const Thermal::Sample& thermal, const Common::Android::X7Pro::Evidence& perf) {
    Decision d;
    d.mode = mode_;
    d.target_profile = current_profile_;
    d.confidence = 0.5f;  // Lower confidence without clock data

    // Thermal is the ONLY causal metric available
    if (thermal.status >= 2) {  // severe or critical
        d.admit_fg = false;
        d.action = Action::SuspendFG;
        d.confidence = 0.9f;
        return d;
    }

    if (thermal.status >= 1) {  // moderate
        d.admit_fg = false;
        d.action = Action::ReduceResolution;
        d.confidence = 0.7f;
        return d;
    }

    // Thermal normal (light/0): use frametime from BUILD19 as proxy
    if (perf.real_p99 > 40.0) {
        d.admit_fg = false;
        d.action = Action::ReduceResolution;
        d.confidence = 0.6f;
    } else if (perf.real_p99 < 28.0) {
        d.admit_fg = true;
        d.action = Action::None;
        d.confidence = 0.8f;
    } else {
        d.admit_fg = true;
        d.action = Action::None;
        d.confidence = 0.5f;
    }

    return d;
}

Decision CausalGovernor::ConservativeDefault() {
    Decision d;
    d.mode = mode_;
    d.admit_fg = true;
    d.action = Action::None;
    d.target_profile = current_profile_;
    d.confidence = 0.0f;
    LOG_WARNING(Common, "[EMAE-GOV] thermal_unavailable conservative_defaults");
    return d;
}

void CausalGovernor::RollbackIfDegraded(const Common::Android::X7Pro::Evidence& perf) {
    if (last_action_ == Action::None) return;
    if (waiting_for_baseline_) {
        // Wait for 30 samples after action before evaluating
        if (decisions_since_action_ < 30) return;
        waiting_for_baseline_ = false;
        return;
    }

    const auto now = std::chrono::steady_clock::now();
    const auto elapsed = std::chrono::duration_cast<std::chrono::seconds>(
        now - last_action_time_).count();

    // Check p99 degradation: >15% worse than baseline for >30s
    if (baseline_p99_ > 0 && perf.real_p99 > baseline_p99_ * 1.15f) {
        if (degradation_start_.time_since_epoch().count() == 0) {
            degradation_start_ = now;
            return;
        }
        const auto degrad_elapsed = std::chrono::duration_cast<std::chrono::seconds>(
            now - degradation_start_).count();
        if (degrad_elapsed >= 30) {
            LOG_WARNING(Common,
                "[EMAE-GOV] rollback action={} reason=p99_degradation baseline={:.1f}ms current={:.1f}ms elapsed={}s",
                ActionName(last_action_), baseline_p99_, perf.real_p99, degrad_elapsed);
            last_action_ = Action::None;
            degradation_start_ = {};
            return;
        }
    } else {
        degradation_start_ = {};
    }
}

std::string CausalGovernor::Diagnostics() const {
    std::ostringstream out;
    out << "EMAE Gov: mode="
        << (mode_ == Thermal::GovernorMode::Full ? "FULL" :
            mode_ == Thermal::GovernorMode::Degraded ? "DEGRADED" : "THERMAL_ONLY")
        << " profile=" << ProfileName(current_profile_)
        << " action=" << ActionName(last_action_)
        << " baseline_p99=" << (baseline_p99_ > 0 ? std::to_string(baseline_p99_) + "ms" : "N/A");
    return out.str();
}

} // namespace EMAE
