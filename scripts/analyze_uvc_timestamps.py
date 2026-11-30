#!/usr/bin/env python3
"""Analyze per-frame UVC recording timestamps and write-integrity metadata."""

from __future__ import annotations

import argparse
import csv
import json
import math
import statistics
from pathlib import Path


def percentile(sorted_values: list[float], probability: float) -> float | None:
    if not sorted_values:
        return None
    position = probability * (len(sorted_values) - 1)
    lower = math.floor(position)
    upper = math.ceil(position)
    if lower == upper:
        return sorted_values[lower]
    weight = position - lower
    return sorted_values[lower] * (1.0 - weight) + sorted_values[upper] * weight


def interval_summary(values: list[float], expected_ms: float) -> dict[str, object]:
    ordered = sorted(values)
    mean = statistics.fmean(values) if values else None
    median = percentile(ordered, 0.5)
    mad = (
        percentile(sorted(abs(value - median) for value in values), 0.5)
        if values and median is not None
        else None
    )

    result: dict[str, object] = {
        "count": len(values),
        "mean_ms": mean,
        "stddev_ms": statistics.pstdev(values) if len(values) > 1 else 0.0,
        "median_ms": median,
        "median_absolute_deviation_ms": mad,
        "min_ms": ordered[0] if ordered else None,
        "p0_1_ms": percentile(ordered, 0.001),
        "p1_ms": percentile(ordered, 0.01),
        "p5_ms": percentile(ordered, 0.05),
        "p95_ms": percentile(ordered, 0.95),
        "p99_ms": percentile(ordered, 0.99),
        "p99_9_ms": percentile(ordered, 0.999),
        "max_ms": ordered[-1] if ordered else None,
    }
    if values:
        for tolerance in (0.10, 0.25, 0.50):
            count = sum(abs(value - expected_ms) <= expected_ms * tolerance for value in values)
            key = f"within_{int(tolerance * 100)}pct"
            result[key] = {"count": count, "ratio": count / len(values)}
        for multiple in (1.5, 2.0, 3.0):
            count = sum(value > expected_ms * multiple for value in values)
            key = f"over_{multiple:g}x"
            result[key] = {"count": count, "ratio": count / len(values)}
        count = sum(value < expected_ms * 0.5 for value in values)
        result["under_0.5x"] = {"count": count, "ratio": count / len(values)}
        result["non_positive"] = sum(value <= 0.0 for value in values)
    return result


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("timestamps", type=Path)
    parser.add_argument("--mjpeg", type=Path)
    parser.add_argument("--expected-fps", type=float, default=240.0)
    parser.add_argument("--output", type=Path)
    args = parser.parse_args()

    steady: list[float] = []
    capture: list[float] = []
    sequences: list[int] = []
    frame_bytes: list[int] = []
    with args.timestamps.open(newline="", encoding="utf-8-sig") as stream:
        reader = csv.DictReader(stream)
        required = {"callback_steady_seconds", "uvc_capture_time_seconds", "sequence", "bytes"}
        missing = required.difference(reader.fieldnames or [])
        if missing:
            parser.error(f"timestamp CSV is missing columns: {', '.join(sorted(missing))}")
        for row in reader:
            steady.append(float(row["callback_steady_seconds"]))
            capture.append(float(row["uvc_capture_time_seconds"]))
            sequences.append(int(row["sequence"]))
            frame_bytes.append(int(row["bytes"]))

    if len(steady) < 2:
        parser.error("timestamp CSV contains fewer than two frames")

    callback_intervals = [(steady[index] - steady[index - 1]) * 1000.0 for index in range(1, len(steady))]
    capture_intervals = [
        (capture[index] - capture[index - 1]) * 1000.0
        for index in range(1, len(capture))
        if capture[index] > 0.0 and capture[index - 1] > 0.0
    ]
    sequence_deltas = [
        (sequences[index] - sequences[index - 1]) & 0xFFFFFFFF for index in range(1, len(sequences))
    ]
    sequence_gap_events = sum(delta != 1 for delta in sequence_deltas)
    missing_sequence_frames = sum(max(0, delta - 1) for delta in sequence_deltas)
    expected_sequence_frames = len(steady) + missing_sequence_frames
    expected_ms = 1000.0 / args.expected_fps
    duration = steady[-1] - steady[0]
    consecutive_callback_intervals = [
        callback_intervals[index] for index, delta in enumerate(sequence_deltas) if delta == 1
    ]
    consecutive_capture_intervals = [
        (capture[index] - capture[index - 1]) * 1000.0
        for index in range(1, len(capture))
        if sequence_deltas[index - 1] == 1 and capture[index] > 0.0 and capture[index - 1] > 0.0
    ]
    normal_capture_interval_ms = statistics.fmean(consecutive_capture_intervals)
    gap_details: list[dict[str, object]] = []
    for index in range(1, len(sequences)):
        sequence_delta = sequence_deltas[index - 1]
        if sequence_delta == 1:
            continue
        gap_capture_dt_ms = (
            (capture[index] - capture[index - 1]) * 1000.0
            if capture[index] > 0.0 and capture[index - 1] > 0.0
            else None
        )
        before_capture_dt_ms = (
            (capture[index - 1] - capture[index - 2]) * 1000.0
            if index >= 2 and capture[index - 1] > 0.0 and capture[index - 2] > 0.0
            else None
        )
        after_capture_dt_ms = (
            (capture[index + 1] - capture[index]) * 1000.0
            if index + 1 < len(capture) and capture[index + 1] > 0.0 and capture[index] > 0.0
            else None
        )
        gap_details.append({
            "frame_index": index,
            "previous_sequence": sequences[index - 1],
            "sequence": sequences[index],
            "sequence_delta": sequence_delta,
            "callback_dt_ms": callback_intervals[index - 1],
            "capture_dt_before_gap_ms": before_capture_dt_ms,
            "capture_dt_across_gap_ms": gap_capture_dt_ms,
            "capture_dt_after_gap_ms": after_capture_dt_ms,
            "capture_gap_multiple_of_normal": (
                gap_capture_dt_ms / normal_capture_interval_ms if gap_capture_dt_ms is not None else None
            ),
            "capture_gap_per_sequence_ms": (
                gap_capture_dt_ms / sequence_delta if gap_capture_dt_ms is not None else None
            ),
        })
    largest = sorted(
        (
            {
                "frame_index": index,
                "sequence": sequences[index],
                "callback_dt_ms": callback_intervals[index - 1],
            }
            for index in range(1, len(steady))
        ),
        key=lambda item: item["callback_dt_ms"],
        reverse=True,
    )[:20]

    byte_sum = sum(frame_bytes)
    mjpeg_size = args.mjpeg.stat().st_size if args.mjpeg else None
    result = {
        "timestamps_csv": str(args.timestamps.resolve()),
        "mjpeg": str(args.mjpeg.resolve()) if args.mjpeg else None,
        "frame_count": len(steady),
        "first_sequence": sequences[0],
        "last_sequence": sequences[-1],
        "sequence_gap_events": sequence_gap_events,
        "missing_sequence_frames": missing_sequence_frames,
        "expected_sequence_frames": expected_sequence_frames,
        "missing_sequence_frame_ratio": missing_sequence_frames / expected_sequence_frames,
        "sequence_gap_details": gap_details,
        "duration_seconds_first_to_last": duration,
        "effective_fps": (len(steady) - 1) / duration if duration > 0.0 else None,
        "expected_fps": args.expected_fps,
        "expected_interval_ms": expected_ms,
        "callback_intervals": interval_summary(callback_intervals, expected_ms),
        "consecutive_sequence_callback_intervals": interval_summary(consecutive_callback_intervals, expected_ms),
        "capture_timestamp_valid_frames": sum(value > 0.0 for value in capture),
        "capture_timestamp_zero_frames": sum(value <= 0.0 for value in capture),
        "capture_intervals": interval_summary(capture_intervals, expected_ms),
        "consecutive_sequence_capture_intervals": interval_summary(consecutive_capture_intervals, expected_ms),
        "normal_capture_interval_ms": normal_capture_interval_ms,
        "frame_bytes_sum": byte_sum,
        "mjpeg_file_bytes": mjpeg_size,
        "write_integrity": mjpeg_size == byte_sum if mjpeg_size is not None else None,
        "average_frame_bytes": statistics.fmean(frame_bytes),
        "average_write_rate_mib_per_second": byte_sum / duration / (1024.0 * 1024.0) if duration > 0.0 else None,
        "largest_callback_intervals": largest,
    }

    serialized = json.dumps(result, ensure_ascii=False, indent=2)
    print(serialized)
    if args.output:
        args.output.parent.mkdir(parents=True, exist_ok=True)
        args.output.write_text(serialized + "\n", encoding="utf-8")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
