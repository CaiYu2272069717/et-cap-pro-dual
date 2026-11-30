from __future__ import annotations

import argparse
import csv
import subprocess
import sys
import time
from pathlib import Path

import cv2
import numpy as np

from validate_xdc_eye_calibrations import OpenCvYoloSeg, draw_pupil


def timestamp_fps(path: Path) -> float | None:
    if not path.is_file():
        return None
    timestamps: list[float] = []
    with path.open("r", newline="", encoding="utf-8-sig") as stream:
        for row in csv.DictReader(stream):
            try:
                timestamps.append(float(row["steady_ms"]))
            except (KeyError, TypeError, ValueError):
                continue
    if len(timestamps) < 2 or timestamps[-1] <= timestamps[0]:
        return None
    return 1000.0 * (len(timestamps) - 1) / (timestamps[-1] - timestamps[0])


def sidecar_for(video: Path) -> Path:
    return video.with_name(f"{video.stem}_timestamps.csv")


def open_encoder(ffmpeg: str, output: Path, width: int, height: int, fps: float, overwrite: bool):
    output.parent.mkdir(parents=True, exist_ok=True)
    command = [
        ffmpeg,
        "-hide_banner",
        "-loglevel",
        "error",
        "-y" if overwrite else "-n",
        "-f",
        "rawvideo",
        "-pixel_format",
        "bgr24",
        "-video_size",
        f"{width}x{height}",
        "-framerate",
        f"{fps:.6f}",
        "-i",
        "-",
        "-an",
        "-c:v",
        "libx264",
        "-preset",
        "medium",
        "-crf",
        "18",
        "-pix_fmt",
        "yuv420p",
        "-movflags",
        "+faststart",
        str(output),
    ]
    return subprocess.Popen(command, stdin=subprocess.PIPE)


def main() -> int:
    parser = argparse.ArgumentParser(description="Run the ET-CAP pupil detector on a video and save an annotated MP4.")
    parser.add_argument("input", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--model", type=Path, default=Path("assets/xdc_lite_eye_pupil_yolo26seg.onnx"))
    parser.add_argument("--timestamps", type=Path, default=None)
    parser.add_argument("--fps", type=float, default=None)
    parser.add_argument("--ffmpeg", default="ffmpeg")
    parser.add_argument("--overwrite", action="store_true")
    args = parser.parse_args()

    if not args.input.is_file():
        parser.error(f"input does not exist: {args.input}")
    if not args.model.is_file():
        parser.error(f"model does not exist: {args.model}")
    if args.output.exists() and not args.overwrite:
        parser.error(f"output already exists (pass --overwrite to replace it): {args.output}")

    capture = cv2.VideoCapture(str(args.input))
    ok, frame = capture.read()
    if not ok or frame is None:
        capture.release()
        raise RuntimeError(f"could not decode the first frame: {args.input}")

    height, width = frame.shape[:2]
    timestamps = args.timestamps or sidecar_for(args.input)
    fps = args.fps or timestamp_fps(timestamps)
    if fps is None or not np.isfinite(fps) or fps <= 0:
        fps = float(capture.get(cv2.CAP_PROP_FPS))
    if not np.isfinite(fps) or fps <= 0:
        fps = 25.0
    nearest_integer_fps = round(fps)
    if nearest_integer_fps > 0 and abs(fps - nearest_integer_fps) / nearest_integer_fps < 0.01:
        fps = float(nearest_integer_fps)

    frame_count = int(capture.get(cv2.CAP_PROP_FRAME_COUNT))
    detector = OpenCvYoloSeg(args.model)
    encoder = open_encoder(args.ffmpeg, args.output, width, height, fps, args.overwrite)
    if encoder.stdin is None:
        raise RuntimeError("failed to open ffmpeg input pipe")

    processed = 0
    detected = 0
    score_sum = 0.0
    started = time.monotonic()
    try:
        while ok and frame is not None:
            result, mask = detector.detect(frame)
            annotated = draw_pupil(frame, result, mask)
            encoder.stdin.write(annotated.tobytes())
            processed += 1
            if result.valid:
                detected += 1
                score_sum += result.score
            if processed == 1 or processed % 100 == 0:
                elapsed = max(time.monotonic() - started, 1e-9)
                total_text = str(frame_count) if frame_count > 0 else "?"
                print(
                    f"frames={processed}/{total_text} detected={detected} speed={processed / elapsed:.1f} fps",
                    flush=True,
                )
            ok, frame = capture.read()
    finally:
        capture.release()
        if encoder.stdin is not None:
            encoder.stdin.close()

    return_code = encoder.wait()
    if return_code != 0:
        raise RuntimeError(f"ffmpeg exited with code {return_code}")

    mean_score = score_sum / detected if detected else 0.0
    print(
        f"complete frames={processed} detected={detected} detection_rate={detected / max(processed, 1):.4f} "
        f"mean_score={mean_score:.4f} source_fps={fps:.6f} output={args.output}",
        flush=True,
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
