from __future__ import annotations

import argparse
import csv
import json
import math
import re
from dataclasses import dataclass
from pathlib import Path

import cv2
import numpy as np


POINT_RE = re.compile(r"point_(\d+)_region_(\d+)_(left_eye|right_eye|scene)\.jpg$", re.IGNORECASE)
YOLO_INPUT_SIZE = 640
PUPIL_CONF_THRESHOLD = 0.25
YOLO_MASK_THRESHOLD = 0.50
CALIBRATION_MARKER_OUTER_RADIUS_SCALE = 1.60
CALIBRATION_MARKER_CUTOUT_RADIUS_SCALE = 0.98
CALIBRATION_MARKER_INNER_BASE_SCALE = 0.40
CIRCLE_MARKER_TARGET_MIDDLE_OUTER_RATIO = (
    CALIBRATION_MARKER_CUTOUT_RADIUS_SCALE / CALIBRATION_MARKER_OUTER_RADIUS_SCALE
)
CIRCLE_MARKER_TARGET_DOT_OUTER_RATIO = (
    CALIBRATION_MARKER_INNER_BASE_SCALE / CALIBRATION_MARKER_OUTER_RADIUS_SCALE
)


@dataclass
class PupilResult:
    valid: bool = False
    score: float = 0.0
    cx: float = math.nan
    cy: float = math.nan
    major_radius: float = math.nan
    minor_radius: float = math.nan
    theta_rad: float = math.nan
    roi_x: int = 0
    roi_y: int = 0
    roi_w: int = 0
    roi_h: int = 0
    mask_pixels: int = 0


@dataclass
class MarkerResult:
    valid: bool = False
    cx: float = math.nan
    cy: float = math.nan
    radius: float = math.nan
    inner_radius: float = math.nan
    score: float = math.nan
    candidates: int = 0


def canonicalize_ellipse(fit) -> tuple[float, float, float, float, float]:
    (cx, cy), (w, h), angle_deg = fit
    major = float(w) * 0.5
    minor = float(h) * 0.5
    theta = math.radians(float(angle_deg))
    if minor > major:
        major, minor = minor, major
        theta += math.pi * 0.5
    theta = ((theta + math.pi * 0.5) % math.pi) - math.pi * 0.5
    return float(cx), float(cy), major, minor, theta


def clipped_rect(x0: float, y0: float, x1: float, y1: float, width: int, height: int) -> tuple[int, int, int, int]:
    left = max(0, min(width - 1, math.floor(x0)))
    top = max(0, min(height - 1, math.floor(y0)))
    right = max(left + 1, min(width, math.ceil(x1)))
    bottom = max(top + 1, min(height, math.ceil(y1)))
    return int(left), int(top), int(right - left), int(bottom - top)


def ellipse_bounding_rect(cx: float, cy: float, major: float, minor: float, theta: float, width: int, height: int):
    cos_t = math.cos(theta)
    sin_t = math.sin(theta)
    half_w = math.sqrt((major * cos_t) ** 2 + (minor * sin_t) ** 2)
    half_h = math.sqrt((major * sin_t) ** 2 + (minor * cos_t) ** 2)
    return clipped_rect(cx - half_w, cy - half_h, cx + half_w, cy + half_h, width, height)


def largest_component(mask: np.ndarray) -> np.ndarray:
    binary = (mask > 127).astype(np.uint8)
    if not binary.any():
        return np.zeros_like(mask, dtype=np.uint8)
    count, labels, stats, _ = cv2.connectedComponentsWithStats(binary, 8)
    if count <= 1:
        return (binary * 255).astype(np.uint8)
    largest = 1 + int(np.argmax(stats[1:, cv2.CC_STAT_AREA]))
    return np.where(labels == largest, 255, 0).astype(np.uint8)


class OpenCvYoloSeg:
    def __init__(self, model_path: Path):
        self.net = cv2.dnn.readNetFromONNX(str(model_path))
        if self.net.empty():
            raise RuntimeError(f"OpenCV loaded an empty network: {model_path}")
        self.output_names = self.net.getUnconnectedOutLayersNames()

    def detect(self, image_bgr: np.ndarray) -> tuple[PupilResult, np.ndarray]:
        if image_bgr is None or image_bgr.size == 0:
            return PupilResult(), np.zeros((1, 1), dtype=np.uint8)
        h, w = image_bgr.shape[:2]
        scale = min(YOLO_INPUT_SIZE / float(w), YOLO_INPUT_SIZE / float(h))
        resized_w = max(1, int(round(w * scale)))
        resized_h = max(1, int(round(h * scale)))
        pad_x = (YOLO_INPUT_SIZE - resized_w) // 2
        pad_y = (YOLO_INPUT_SIZE - resized_h) // 2

        image_rgb = cv2.cvtColor(image_bgr, cv2.COLOR_BGR2RGB)
        letterbox = np.full((YOLO_INPUT_SIZE, YOLO_INPUT_SIZE, 3), 114, dtype=np.uint8)
        resized = cv2.resize(image_rgb, (resized_w, resized_h), interpolation=cv2.INTER_LINEAR)
        letterbox[pad_y : pad_y + resized_h, pad_x : pad_x + resized_w] = resized

        blob = cv2.dnn.blobFromImage(
            letterbox,
            1.0 / 255.0,
            (YOLO_INPUT_SIZE, YOLO_INPUT_SIZE),
            swapRB=False,
            crop=False,
        )
        self.net.setInput(blob)
        outputs = self.net.forward(self.output_names)
        detections, prototype = self._split_outputs(outputs)
        if detections is None or prototype is None:
            return PupilResult(), np.zeros((h, w), dtype=np.uint8)

        row = self._best_detection_row(detections, prototype.shape[0])
        if row is None:
            return PupilResult(), np.zeros((h, w), dtype=np.uint8)

        score_count = detections.shape[1] - 4 - prototype.shape[0]
        coeff_start = 4 + score_count
        score = float(detections[row, 4])
        x0, y0, x1, y1 = [float(v) for v in detections[row, :4]]
        if score_count != 2:
            cx, cy, bw, bh = x0, y0, x1, y1
            if cx <= 1.5 and cy <= 1.5 and bw <= 1.5 and bh <= 1.5:
                cx *= YOLO_INPUT_SIZE
                cy *= YOLO_INPUT_SIZE
                bw *= YOLO_INPUT_SIZE
                bh *= YOLO_INPUT_SIZE
            x0 = cx - bw * 0.5
            y0 = cy - bh * 0.5
            x1 = cx + bw * 0.5
            y1 = cy + bh * 0.5
        else:
            if x0 <= 1.5 and y0 <= 1.5 and x1 <= 1.5 and y1 <= 1.5:
                x0 *= YOLO_INPUT_SIZE
                y0 *= YOLO_INPUT_SIZE
                x1 *= YOLO_INPUT_SIZE
                y1 *= YOLO_INPUT_SIZE
            if x1 < x0:
                x0, x1 = x1, x0
            if y1 < y0:
                y0, y1 = y1, y0

        coeff = detections[row, coeff_start : coeff_start + prototype.shape[0]]
        mask = self._mask_for_candidate(
            prototype,
            coeff,
            (x0, y0, x1, y1),
            pad_x,
            pad_y,
            resized_w,
            resized_h,
            w,
            h,
        )
        result = self._fit_pupil(mask, score, w, h)
        return result, mask

    @staticmethod
    def _split_outputs(outputs: list[np.ndarray]) -> tuple[np.ndarray | None, np.ndarray | None]:
        detections = None
        prototype = None
        for output in outputs:
            arr = np.asarray(output, dtype=np.float32)
            if arr.ndim == 4 and arr.shape[1] <= 128:
                prototype = arr[0]
            elif arr.ndim == 3 and arr.shape[2] <= 128:
                prototype = np.moveaxis(arr[0], -1, 0)
        if prototype is None:
            return None, None
        for output in outputs:
            arr = np.asarray(output, dtype=np.float32)
            if arr.ndim == 3:
                candidate = arr[0]
                if candidate.shape[0] <= 256 and candidate.shape[1] > candidate.shape[0]:
                    candidate = candidate.T
                if candidate.shape[1] >= prototype.shape[0] + 5:
                    detections = candidate
                    break
            elif arr.ndim == 2:
                candidate = arr
                if candidate.shape[0] <= 256 and candidate.shape[1] > candidate.shape[0]:
                    candidate = candidate.T
                if candidate.shape[1] >= prototype.shape[0] + 5:
                    detections = candidate
                    break
        return detections, prototype

    @staticmethod
    def _best_detection_row(detections: np.ndarray, mask_channels: int) -> int | None:
        score_count = detections.shape[1] - 4 - mask_channels
        if score_count <= 0:
            return None
        best = None
        best_score = -1.0
        for row in range(detections.shape[0]):
            score = float(detections[row, 4])
            if score_count > 2:
                objectness = float(detections[row, 4])
                class_score = float(np.max(detections[row, 5 : 4 + score_count]))
                score = objectness * class_score
            if score >= PUPIL_CONF_THRESHOLD and score > best_score:
                best_score = score
                best = row
        return best

    @staticmethod
    def _mask_for_candidate(
        prototype: np.ndarray,
        coeff: np.ndarray,
        box: tuple[float, float, float, float],
        pad_x: int,
        pad_y: int,
        resized_w: int,
        resized_h: int,
        original_w: int,
        original_h: int,
    ) -> np.ndarray:
        mask_small = np.tensordot(coeff.astype(np.float32), prototype.astype(np.float32), axes=(0, 0))
        mask_small = 1.0 / (1.0 + np.exp(-mask_small))
        mask_input = cv2.resize(mask_small, (YOLO_INPUT_SIZE, YOLO_INPUT_SIZE), interpolation=cv2.INTER_LINEAR)
        mask_input = (mask_input > YOLO_MASK_THRESHOLD).astype(np.uint8) * 255
        x, y, bw, bh = clipped_rect(*box, YOLO_INPUT_SIZE, YOLO_INPUT_SIZE)
        cropped = np.zeros_like(mask_input, dtype=np.uint8)
        cropped[y : y + bh, x : x + bw] = mask_input[y : y + bh, x : x + bw]
        content = cropped[pad_y : pad_y + resized_h, pad_x : pad_x + resized_w]
        original = cv2.resize(content, (original_w, original_h), interpolation=cv2.INTER_NEAREST)
        return largest_component(original)

    @staticmethod
    def _fit_pupil(mask: np.ndarray, score: float, width: int, height: int) -> PupilResult:
        if mask is None or not np.any(mask):
            return PupilResult(score=score)
        contours, _ = cv2.findContours(mask, cv2.RETR_EXTERNAL, cv2.CHAIN_APPROX_NONE)
        if not contours:
            return PupilResult(score=score)
        contour = max(contours, key=cv2.contourArea)
        if len(contour) < 5:
            return PupilResult(score=score, mask_pixels=int(np.count_nonzero(mask)))
        try:
            cx, cy, major, minor, theta = canonicalize_ellipse(cv2.fitEllipse(contour))
        except cv2.error:
            return PupilResult(score=score, mask_pixels=int(np.count_nonzero(mask)))
        rx, ry, rw, rh = ellipse_bounding_rect(cx, cy, major, minor, theta, width, height)
        return PupilResult(
            valid=True,
            score=score,
            cx=cx,
            cy=cy,
            major_radius=major,
            minor_radius=minor,
            theta_rad=theta,
            roi_x=rx,
            roi_y=ry,
            roi_w=rw,
            roi_h=rh,
            mask_pixels=int(np.count_nonzero(mask)),
        )


def clamp01(value: float) -> float:
    return min(1.0, max(0.0, value))


def ratio_score(ratio: float, target: float) -> float:
    if target <= 0:
        return 0.0
    return clamp01(1.0 - abs(ratio - target) / target)


def mean_in_circle(gray: np.ndarray, center: tuple[float, float], radius: float) -> float:
    mask = np.zeros(gray.shape[:2], dtype=np.uint8)
    cv2.circle(mask, (int(round(center[0])), int(round(center[1]))), max(1, int(round(radius))), 255, -1, cv2.LINE_AA)
    return float(cv2.mean(gray, mask)[0])


def mean_in_annulus(gray: np.ndarray, center: tuple[float, float], inner: float, outer: float) -> float:
    mask = np.zeros(gray.shape[:2], dtype=np.uint8)
    cv2.circle(mask, (int(round(center[0])), int(round(center[1]))), max(1, int(round(outer))), 255, -1, cv2.LINE_AA)
    if inner > 0:
        cv2.circle(mask, (int(round(center[0])), int(round(center[1]))), max(0, int(round(inner))), 0, -1, cv2.LINE_AA)
    return float(cv2.mean(gray, mask)[0])


def nested_candidates(parent: int, hierarchy: np.ndarray, max_depth: int) -> list[int]:
    if hierarchy is None or parent < 0 or max_depth <= 0:
        return []
    h = hierarchy[0]
    result: list[int] = []
    stack: list[tuple[int, int]] = []
    child = int(h[parent][2])
    while child >= 0:
        stack.append((child, 1))
        child = int(h[child][0])
    while stack:
        index, depth = stack.pop()
        result.append(index)
        if depth >= max_depth:
            continue
        child = int(h[index][2])
        while child >= 0:
            stack.append((child, depth + 1))
            child = int(h[child][0])
    return result


def detect_circle_marker(image_bgr: np.ndarray) -> MarkerResult:
    if image_bgr is None or image_bgr.size == 0:
        return MarkerResult()
    gray = cv2.cvtColor(image_bgr, cv2.COLOR_BGR2GRAY) if image_bgr.ndim == 3 else image_bgr
    min_dim = min(gray.shape[:2])
    min_radius = max(4.0, min_dim * 0.004)
    max_radius = max(min_radius + 1.0, min_dim * 0.25)
    min_area = math.pi * min_radius * min_radius * 0.15
    blurred = cv2.GaussianBlur(gray, (5, 5), 0)
    best = MarkerResult()
    best_score = -float("inf")
    candidate_count = 0
    target_ring = 1.0 / CIRCLE_MARKER_TARGET_MIDDLE_OUTER_RATIO
    target_dot = 1.0 / CIRCLE_MARKER_TARGET_DOT_OUTER_RATIO

    for c in (36.0, 18.0, 3.0):
        binary = cv2.adaptiveThreshold(
            blurred, 255, cv2.ADAPTIVE_THRESH_GAUSSIAN_C, cv2.THRESH_BINARY, 29, c
        )
        contours, hierarchy = cv2.findContours(binary, cv2.RETR_TREE, cv2.CHAIN_APPROX_TC89_KCOS)
        if hierarchy is None:
            continue
        candidates = {}
        valid = set()
        for i, contour in enumerate(contours):
            if len(contour) < 5:
                continue
            area = abs(float(cv2.contourArea(contour)))
            if area < min_area:
                continue
            try:
                fit = cv2.fitEllipse(contour)
            except cv2.error:
                continue
            (_, _), (fw, fh), _ = fit
            major = max(float(fw), float(fh))
            minor = min(float(fw), float(fh))
            if major <= 0 or minor <= 0:
                continue
            radius = 0.25 * (major + minor)
            center = fit[0]
            if not (min_radius <= radius <= max_radius):
                continue
            if center[0] < 0 or center[1] < 0 or center[0] >= gray.shape[1] or center[1] >= gray.shape[0]:
                continue
            circularity = minor / major
            if circularity < 0.35:
                continue
            candidates[i] = (center, radius, circularity)
            valid.add(i)
            candidate_count += 1

        for outer_idx in list(valid):
            outer_center, outer_radius, outer_circularity = candidates[outer_idx]
            for middle_idx in nested_candidates(outer_idx, hierarchy, 2):
                if middle_idx not in valid:
                    continue
                middle_center, middle_radius, middle_circularity = candidates[middle_idx]
                if outer_radius <= middle_radius:
                    continue
                ring_ratio = outer_radius / middle_radius
                if ring_ratio <= 1.2 or ring_ratio >= 2.0:
                    continue
                for dot_idx in nested_candidates(middle_idx, hierarchy, 2):
                    if dot_idx not in valid:
                        continue
                    dot_center, dot_radius, dot_circularity = candidates[dot_idx]
                    if middle_radius <= dot_radius:
                        continue
                    dot_ratio = outer_radius / dot_radius
                    if dot_ratio <= 2.5 or dot_ratio >= 6.0:
                        continue
                    outer_dot_dist = float(np.linalg.norm(np.asarray(outer_center) - np.asarray(dot_center)))
                    outer_middle_dist = float(np.linalg.norm(np.asarray(outer_center) - np.asarray(middle_center)))
                    max_center_dist = max(5.0, outer_radius * 0.22)
                    if outer_dot_dist > max_center_dist or outer_middle_dist > max_center_dist:
                        continue
                    center = (
                        (outer_center[0] + middle_center[0] + dot_center[0]) / 3.0,
                        (outer_center[1] + middle_center[1] + dot_center[1]) / 3.0,
                    )
                    ring_mean = mean_in_annulus(gray, center, dot_radius * 1.25, middle_radius * 0.88)
                    outer_mean = mean_in_annulus(gray, center, middle_radius * 1.05, outer_radius * 0.92)
                    dot_mean = mean_in_circle(gray, center, dot_radius * 0.75)
                    if outer_mean <= ring_mean + 3.0 or dot_mean <= ring_mean + 3.0:
                        continue
                    alignment_score = clamp01(1.0 - (outer_dot_dist + outer_middle_dist) / (2.0 * max_center_dist))
                    size_score = clamp01(outer_radius / (min_dim * 0.055))
                    brightness_score = clamp01((outer_mean - ring_mean) / 70.0) + clamp01((dot_mean - ring_mean) / 70.0)
                    score = (
                        2.2 * alignment_score
                        + 0.4 * size_score
                        + 0.7 * brightness_score
                        + outer_circularity
                        + 0.6 * dot_circularity
                        + 1.2 * ratio_score(ring_ratio, target_ring)
                        + 1.0 * ratio_score(dot_ratio, target_dot)
                        + 0.8 * middle_circularity
                    )
                    if score > best_score:
                        best_score = score
                        best = MarkerResult(
                            valid=True,
                            cx=float(center[0]),
                            cy=float(center[1]),
                            radius=float(outer_radius),
                            inner_radius=float(dot_radius),
                            score=float(score),
                        )
    best.candidates = candidate_count
    return best


def draw_pupil(image: np.ndarray, result: PupilResult, mask: np.ndarray | None) -> np.ndarray:
    vis = image.copy()
    if mask is not None and mask.shape[:2] == vis.shape[:2] and np.any(mask):
        overlay = vis.copy()
        overlay[mask > 0] = (0, 180, 255)
        vis = cv2.addWeighted(overlay, 0.35, vis, 0.65, 0)
    if result.valid:
        center = (int(round(result.cx)), int(round(result.cy)))
        axes = (int(round(result.major_radius)), int(round(result.minor_radius)))
        cv2.rectangle(
            vis,
            (result.roi_x, result.roi_y),
            (result.roi_x + result.roi_w, result.roi_y + result.roi_h),
            (80, 220, 80),
            1,
            cv2.LINE_AA,
        )
        cv2.ellipse(vis, center, axes, math.degrees(result.theta_rad), 0, 360, (0, 255, 0), 2, cv2.LINE_AA)
        cv2.circle(vis, center, 3, (0, 0, 255), -1, cv2.LINE_AA)
    cv2.putText(vis, f"score={result.score:.3f}", (8, 22), cv2.FONT_HERSHEY_SIMPLEX, 0.6, (255, 255, 255), 2, cv2.LINE_AA)
    return vis


def draw_scene_marker(image: np.ndarray, marker: MarkerResult) -> np.ndarray:
    vis = image.copy()
    if marker.valid:
        center = (int(round(marker.cx)), int(round(marker.cy)))
        cv2.circle(vis, center, int(round(marker.radius)), (0, 255, 0), 3, cv2.LINE_AA)
        cv2.drawMarker(vis, center, (0, 255, 0), cv2.MARKER_CROSS, 42, 3, cv2.LINE_AA)
    cv2.putText(
        vis,
        f"marker={marker.valid} score={marker.score:.2f}" if marker.valid else f"marker=false candidates={marker.candidates}",
        (12, 32),
        cv2.FONT_HERSHEY_SIMPLEX,
        0.8,
        (255, 255, 255),
        2,
        cv2.LINE_AA,
    )
    return vis


def fit_mapping(samples: list[dict], eye: str) -> dict | None:
    rows = []
    for sample in samples:
        pupil = sample[eye]
        marker = sample["marker"]
        if pupil.valid and marker.valid:
            rows.append((pupil.cx, pupil.cy, marker.cx, marker.cy))
    if len(rows) < 5:
        return None
    design = np.array([[1.0, cx, cy, cx * cx, cy * cy] for cx, cy, _, _ in rows], dtype=np.float64)
    target_u = np.array([u for _, _, u, _ in rows], dtype=np.float64)
    target_v = np.array([v for _, _, _, v in rows], dtype=np.float64)
    coeff_u, *_ = np.linalg.lstsq(design, target_u, rcond=None)
    coeff_v, *_ = np.linalg.lstsq(design, target_v, rcond=None)
    pred_u = design @ coeff_u
    pred_v = design @ coeff_v
    errors = np.sqrt((pred_u - target_u) ** 2 + (pred_v - target_v) ** 2)
    return {
        "sample_count": len(rows),
        "mean_error_px": float(np.mean(errors)),
        "max_error_px": float(np.max(errors)),
        "u_coefficients": [float(v) for v in coeff_u],
        "v_coefficients": [float(v) for v in coeff_v],
    }


def collect_records(root: Path, limit: int | None) -> list[Path]:
    records = [p for p in root.iterdir() if p.is_dir() and (p / "calibration_frames").is_dir()]
    records.sort(key=lambda p: p.stat().st_mtime, reverse=True)
    return records[:limit] if limit else records


def process_record(record: Path, detector: OpenCvYoloSeg, output_root: Path, replace_source_annotations: bool) -> dict:
    frames = record / "calibration_frames"
    output_dir = output_root / record.name
    eye_dir = output_dir / "eye_annotations"
    scene_dir = output_dir / "scene_annotations"
    eye_dir.mkdir(parents=True, exist_ok=True)
    scene_dir.mkdir(parents=True, exist_ok=True)

    grouped: dict[tuple[int, int], dict[str, Path]] = {}
    for path in frames.iterdir():
        match = POINT_RE.match(path.name)
        if not match:
            continue
        point = int(match.group(1))
        region = int(match.group(2))
        kind = match.group(3).lower()
        grouped.setdefault((point, region), {})[kind] = path

    rows = []
    samples = []
    for (point, region), paths in sorted(grouped.items()):
        sample = {"point": point, "region": region, "left_eye": PupilResult(), "right_eye": PupilResult(), "marker": MarkerResult()}
        for eye in ("left_eye", "right_eye"):
            path = paths.get(eye)
            if path is None:
                continue
            image = cv2.imread(str(path), cv2.IMREAD_COLOR)
            result, mask = detector.detect(image)
            sample[eye] = result
            annotated = draw_pupil(image, result, mask)
            cv2.imwrite(str(eye_dir / f"point_{point:02d}_region_{region:02d}_{eye}_annotated.jpg"), annotated)
            if replace_source_annotations:
                cv2.imwrite(str(frames / f"point_{point:02d}_region_{region:02d}_{eye}_annotated.jpg"), annotated)
        scene_path = paths.get("scene")
        if scene_path is not None:
            scene = cv2.imread(str(scene_path), cv2.IMREAD_COLOR)
            marker = detect_circle_marker(scene)
            sample["marker"] = marker
            cv2.imwrite(str(scene_dir / f"point_{point:02d}_region_{region:02d}_scene_marker.jpg"), draw_scene_marker(scene, marker))
        samples.append(sample)
        for eye in ("left_eye", "right_eye"):
            result = sample[eye]
            rows.append(
                {
                    "record": record.name,
                    "point_index": point,
                    "region": region,
                    "eye": eye,
                    "pupil_valid": result.valid,
                    "pupil_score": result.score,
                    "eye_cx": result.cx,
                    "eye_cy": result.cy,
                    "major_radius": result.major_radius,
                    "minor_radius": result.minor_radius,
                    "theta_rad": result.theta_rad,
                    "roi_x": result.roi_x,
                    "roi_y": result.roi_y,
                    "roi_width": result.roi_w,
                    "roi_height": result.roi_h,
                    "mask_pixels": result.mask_pixels,
                    "marker_valid": sample["marker"].valid,
                    "marker_u": sample["marker"].cx,
                    "marker_v": sample["marker"].cy,
                    "marker_score": sample["marker"].score,
                }
            )

    mappings = {
        "left_eye": fit_mapping(samples, "left_eye"),
        "right_eye": fit_mapping(samples, "right_eye"),
    }
    summary = {
        "record": record.name,
        "point_count": len(samples),
        "scene_marker_detected": sum(1 for s in samples if s["marker"].valid),
        "left_eye_detected": sum(1 for s in samples if s["left_eye"].valid),
        "right_eye_detected": sum(1 for s in samples if s["right_eye"].valid),
        "left_eye_detection_rate": sum(1 for s in samples if s["left_eye"].valid) / max(len(samples), 1),
        "right_eye_detection_rate": sum(1 for s in samples if s["right_eye"].valid) / max(len(samples), 1),
        "mappings": mappings,
    }

    with (output_dir / "eye_detections.csv").open("w", newline="", encoding="utf-8") as f:
        writer = csv.DictWriter(f, fieldnames=list(rows[0].keys()) if rows else [])
        if rows:
            writer.writeheader()
            writer.writerows(rows)
    (output_dir / "mapping.json").write_text(json.dumps(summary, indent=2, ensure_ascii=False), encoding="utf-8")
    return summary


def main() -> None:
    parser = argparse.ArgumentParser(description="Validate XDC eye pupil segmentation and cxcy2uv mappings.")
    parser.add_argument("--root", default=r"C:\Users\yfson\Videos\XDC-CAP")
    parser.add_argument("--model", default=r"assets\xdc_lite_eye_pupil_yolo26seg.onnx")
    parser.add_argument("--output", default=r"outputs\xdc_eye_validation")
    parser.add_argument("--limit", type=int, default=0, help="Newest calibration-record limit. 0 means all.")
    parser.add_argument(
        "--replace-source-annotations",
        action="store_true",
        help="Overwrite *_left_eye_annotated.jpg and *_right_eye_annotated.jpg in source calibration_frames.",
    )
    args = parser.parse_args()

    root = Path(args.root)
    model = Path(args.model)
    output = Path(args.output)
    output.mkdir(parents=True, exist_ok=True)

    detector = OpenCvYoloSeg(model)
    summaries = []
    for record in collect_records(root, args.limit or None):
        summaries.append(process_record(record, detector, output, args.replace_source_annotations))

    summary_rows = []
    for item in summaries:
        left_map = item["mappings"]["left_eye"]
        right_map = item["mappings"]["right_eye"]
        summary_rows.append(
            {
                "record": item["record"],
                "point_count": item["point_count"],
                "scene_marker_detected": item["scene_marker_detected"],
                "left_eye_detected": item["left_eye_detected"],
                "left_eye_detection_rate": item["left_eye_detection_rate"],
                "left_mapping_samples": 0 if left_map is None else left_map["sample_count"],
                "left_mapping_mean_error_px": math.nan if left_map is None else left_map["mean_error_px"],
                "left_mapping_max_error_px": math.nan if left_map is None else left_map["max_error_px"],
                "right_eye_detected": item["right_eye_detected"],
                "right_eye_detection_rate": item["right_eye_detection_rate"],
                "right_mapping_samples": 0 if right_map is None else right_map["sample_count"],
                "right_mapping_mean_error_px": math.nan if right_map is None else right_map["mean_error_px"],
                "right_mapping_max_error_px": math.nan if right_map is None else right_map["max_error_px"],
            }
        )
    if summary_rows:
        with (output / "summary.csv").open("w", newline="", encoding="utf-8") as f:
            writer = csv.DictWriter(f, fieldnames=list(summary_rows[0].keys()))
            writer.writeheader()
            writer.writerows(summary_rows)
    (output / "summary.json").write_text(json.dumps(summaries, indent=2, ensure_ascii=False), encoding="utf-8")
    print(json.dumps({"records": len(summaries), "output": str(output)}, ensure_ascii=False, indent=2))


if __name__ == "__main__":
    main()
