#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""
EMAE Log Parser — converts [X7PRO-B19-SUMMARY] and [EMAE-*] log entries to CSV.

Usage:
    python3 scripts/emae_parse_log.py <log_file>

Input: logcat output filtered for X7PRO-B19 and EMAE entries.
Output: CSV to stdout with columns:
    timestamp_s, profile, p1_ms, p50_ms, p95_ms, p99_ms, temperature_c,
    cpu_clock_mhz, gpu_clock_mhz, fg_phase, governor_action, governor_mode,
    rollback_reason, real_produced, real_presented, synthetic_attempted,
    synthetic_presented, synthetic_dropped
"""

import re
import sys
from dataclasses import dataclass, field
from typing import Optional

@dataclass
class FrameSample:
    timestamp_s: float = 0.0
    profile: str = "Throughput"
    p1_ms: float = 0.0
    p50_ms: float = 0.0
    p95_ms: float = 0.0
    p99_ms: float = 0.0
    temperature_c: float = 0.0
    cpu_clock_mhz: float = 0.0
    gpu_clock_mhz: float = 0.0
    fg_phase: str = "inactive"
    governor_action: str = "None"
    governor_mode: str = "THERMAL_ONLY"
    rollback_reason: str = ""
    real_produced: int = 0
    real_presented: int = 0
    synthetic_attempted: int = 0
    synthetic_presented: int = 0
    synthetic_dropped: int = 0

def parse_float(s: str) -> float:
    try:
        return float(s)
    except (ValueError, TypeError):
        return 0.0

def parse_int(s: str) -> int:
    try:
        return int(s)
    except (ValueError, TypeError):
        return 0

def parse_summary_block(lines: list[str], start_idx: int) -> tuple[FrameSample, int]:
    """Parse a [X7PRO-B19-SUMMARY] block starting at start_idx."""
    sample = FrameSample()
    i = start_idx

    while i < len(lines):
        line = lines[i].strip()

        if line.startswith("[X7PRO-B19-SUMMARY]"):
            i += 1
            continue

        # Parse REAL section
        if "p50:" in line and "p95:" in line and "p99:" in line:
            m = re.search(r"p50:\s*([\d.]+)\s*ms.*p95:\s*([\d.]+)\s*ms.*p99:\s*([\d.]+)\s*ms", line)
            if m:
                sample.p50_ms = parse_float(m.group(2))
                sample.p95_ms = parse_float(m.group(3))
                sample.p99_ms = parse_float(m.group(4))

        if "1% low:" in line:
            m = re.search(r"1%\s*low:\s*([\d.]+)", line)
            if m:
                low_fps = parse_float(m.group(1))
                if low_fps > 0:
                    sample.p1_ms = 1000.0 / low_fps

        if "Produced:" in line:
            m = re.search(r"Produced:\s*(\d+)", line)
            if m:
                sample.real_produced = parse_int(m.group(1))

        if "Presented:" in line and "synthetic" not in line.lower():
            m = re.search(r"Presented:\s*(\d+)", line)
            if m:
                sample.real_presented = parse_int(m.group(1))

        # Parse SYNTHETIC (FG) section
        if "Attempted:" in line:
            m = re.search(r"Attempted:\s*(\d+)", line)
            if m:
                sample.synthetic_attempted = parse_int(m.group(1))

        if "Presented:" in line and i > 0 and "SYNTHETIC" in "".join(lines[max(0,i-3):i]):
            m = re.search(r"Presented:\s*(\d+)", line)
            if m:
                sample.synthetic_presented = parse_int(m.group(1))

        if "Dropped:" in line:
            m = re.search(r"Dropped:\s*(\d+)", line)
            if m:
                sample.synthetic_dropped = parse_int(m.group(1))

        # Parse EMAE lines
        if "[EMAE-GOV]" in line:
            if "mode=" in line:
                m = re.search(r"mode=(\w+)", line)
                if m:
                    sample.governor_mode = m.group(1)
            if "action=" in line:
                m = re.search(r"action=(\w+)", line)
                if m:
                    sample.governor_action = m.group(1)
            if "rollback" in line:
                m = re.search(r"reason=(\w+)", line)
                if m:
                    sample.rollback_reason = m.group(1)

        if "[EMAE-PROFILE]" in line:
            if "FrametimeLock" in line:
                sample.profile = "FrametimeLock"
            elif "Throughput" in line:
                sample.profile = "Throughput"

        if "[EMAE Thermal]" in line or "EMAE Thermal:" in line:
            if "thermal=" in line:
                m = re.search(r"skin=([\d]+)C", line)
                if m:
                    sample.temperature_c = parse_float(m.group(1))
            if "cpu=" in line:
                m = re.search(r"cpu=(\d+)MHz", line)
                if m:
                    sample.cpu_clock_mhz = parse_float(m.group(1))
            if "gpu=" in line:
                m = re.search(r"gpu=(\d+)MHz", line)
                if m:
                    sample.gpu_clock_mhz = parse_float(m.group(1))

        # End of block
        if line == "" and i > start_idx + 2:
            break
        if i > start_idx + 50:
            break

        i += 1

    return sample, i

def parse_log(log_file: str) -> list[FrameSample]:
    samples = []
    with open(log_file, 'r', encoding='utf-8', errors='replace') as f:
        lines = f.readlines()

    i = 0
    session_start = 0.0
    while i < len(lines):
        line = lines[i]
        if "[X7PRO-B19-SUMMARY]" in line:
            # Extract timestamp from logcat prefix
            ts_match = re.match(r"(\d+)-(\d+)\s+([\d:.]+)", line)
            if ts_match:
                mins, secs = ts_match.group(2), ts_match.group(3)
                timestamp = int(mins) * 60 + float(secs)
                if session_start == 0:
                    session_start = timestamp
            else:
                timestamp = len(samples) * 10.0

            sample, end_i = parse_summary_block(lines, i)
            sample.timestamp_s = timestamp - session_start
            if sample.p99_ms > 0 or sample.real_produced > 0:
                samples.append(sample)
            i = end_i
        else:
            i += 1

    return samples

def main():
    if len(sys.argv) < 2:
        print("Usage: python3 emae_parse_log.py <log_file>", file=sys.stderr)
        sys.exit(1)

    log_file = sys.argv[1]
    samples = parse_log(log_file)

    # CSV header
    header = ("timestamp_s,profile,p1_ms,p50_ms,p95_ms,p99_ms,temperature_c,"
              "cpu_clock_mhz,gpu_clock_mhz,fg_phase,governor_action,governor_mode,"
              "rollback_reason,real_produced,real_presented,synthetic_attempted,"
              "synthetic_presented,synthetic_dropped")
    print(header)

    for s in samples:
        row = (f"{s.timestamp_s:.1f},{s.profile},{s.p1_ms:.2f},{s.p50_ms:.2f},"
               f"{s.p95_ms:.2f},{s.p99_ms:.2f},{s.temperature_c:.1f},"
               f"{s.cpu_clock_mhz:.0f},{s.gpu_clock_mhz:.0f},{s.fg_phase},"
               f"{s.governor_action},{s.governor_mode},{s.rollback_reason},"
               f"{s.real_produced},{s.real_presented},{s.synthetic_attempted},"
               f"{s.synthetic_presented},{s.synthetic_dropped}")
        print(row)

if __name__ == "__main__":
    main()
