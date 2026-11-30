from __future__ import annotations

import argparse
import shutil
import sys
from pathlib import Path


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(description="Export the XDC-Lite YOLO26-Seg pupil model to ONNX.")
    parser.add_argument("--weights", default="assets/xdc_lite_eye_pupil_yolo26seg.pt")
    parser.add_argument("--output", default="assets/xdc_lite_eye_pupil_yolo26seg.onnx")
    parser.add_argument("--yolo-repo", default=None, help="Optional YOLO26 repository path containing ultralytics.")
    parser.add_argument("--imgsz", type=int, default=640)
    parser.add_argument("--opset", type=int, default=12)
    return parser.parse_args()


def main() -> None:
    args = parse_args()
    repo_root = Path(__file__).resolve().parents[1]
    weights = Path(args.weights)
    if not weights.is_absolute():
        weights = repo_root / weights
    output = Path(args.output)
    if not output.is_absolute():
        output = repo_root / output

    if args.yolo_repo:
        sys.path.insert(0, str(Path(args.yolo_repo).resolve()))

    from ultralytics import YOLO

    model = YOLO(str(weights))
    exported = Path(
        model.export(
            format="onnx",
            imgsz=args.imgsz,
            opset=args.opset,
            simplify=False,
            dynamic=False,
        )
    )
    if not exported.is_absolute():
        exported = weights.parent / exported

    output.parent.mkdir(parents=True, exist_ok=True)
    if exported.resolve() != output.resolve():
        shutil.copyfile(exported, output)
    print(output)


if __name__ == "__main__":
    main()
