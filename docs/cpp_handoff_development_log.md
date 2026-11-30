# C++ Handoff Notes

ETCAP-Pro is derived from `ETCAP-QT` but is intentionally narrowed to a specific camera combination and UI design.

Important differences:

- Camera roles are assigned only after enumerating UVC MJPG modes; product/friendly names are diagnostic text, not
  classification inputs. Scene requires `1920x1080@30`, preserving both known `0x0edc:0x2b10` and `0x10bb:0x2b08`
  batches without name aliases.
- Capability probing persists the successful UVC subdevice together with bus/address identity. UI capture and
  `uvc_smoke` reopen only that enumerated subdevice, preventing a second probe from binding another interface.
- XDC-Lite is identified by its enumerated `320x240@120` mode and captured at `640x480@30`. XDC-Pro is identified by
  its `640x480@24` descriptor, which is overridden to actual `240fps` only after the descriptor probe.
- Lite Eye cameras use fisheye parameters from `assets/xdc_lite_eye_fisheye_calibration.yaml`. Runtime preview snapshots are
  undistorted with the original calibration focal length, Left Eye is rotated 180 degrees, and eye previews/manual
  samples keep the full `640x480` frame. Pro Eye does not load or apply distortion parameters.
- Pro callbacks only update the latest raw MJPEG slot and the recorder at capture rate; the Qt UI consumes the newest
  slot at 30fps, applies optional Lite undistortion and Left Eye rotation exactly once, and displays that image directly,
  keeping the 240fps acquisition callback free of decode/rotate/re-encode work.
- The UI uses `Desktop 1.png` geometry, `assets/JetBrainsMono-Regular.ttf`, and starts maximized, with the scene preview on the left and stacked 4:3 eye previews on the right.
- `Switch` moves a single active eye camera between `Left Eye` and `Right Eye`; when two eye cameras are active, it exchanges left/right binding. With both eyes active, `Left Eye` is the default stability baseline.
- The visible UI has no camera drop-downs; hidden combo boxes only hold internal logical-slot selection. `Switch` uses a
  two-phase stop/rebind/start sequence and restarts Scene before Eye so Windows USB bandwidth is renegotiated. Capture
  workers detect start-with-zero-frames and later stalls, close the complete libuvc attempt, and retry up to a bounded
  limit rather than displaying `Detecting...` forever.
- GUI close, `aboutToQuit`, and destruction call one idempotent shutdown routine: stop timers/callbacks, close
  calibration/recording files, join DNN workers, then stop UVC streams and join capture threads.
- Calibration opens from a small setup dialog; `Start` fullscreen-calibrates on the dialog's current monitor.
- Live preview YOLO inference uses ONNX Runtime DirectML on the high-performance DirectX 12 GPU. CUDA and cuDNN are not
  required. The model-selection path selects
  `assets/xdc_lite_eye_pupil_yolo26seg.onnx` or
  `assets/xdc_pro_eye_pupil_yolo26seg.onnx` from the enumerated
  camera model, with confidence threshold `0.25`. Runtime/build/package paths require the exact model-specific file and
  never fall back to legacy `best.onnx` or the other camera's weights.
- Each eye uses a background latest-frame worker. The worker applies the same camera-specific transform as the preview
  before YOLO (Lite fisheye correction plus configured Left Eye rotation), and the eye panel draws the resulting green
  ROI/ellipse together with backend, confidence, searching/error, and stability status.
- Runtime asset lookup is anchored to the executable directory and never searches the process working directory. A
  model is accepted only after an initial DirectML forward pass validates the supported YOLO-Seg tensors; all runtime
  and postprocessing exceptions are contained and surfaced as detector errors.
- The stability gate accepts a calibration point automatically when either active eye passes; `Enter` / `Return`
  remains a manual override. Acceptance saves the corresponding latest preprocessed left-eye preview frame,
  right-eye preview frame, and scene preview frame together.
- Calibration supports 5-point, 9-point, and 16-point concentric-circle marker modes with a white outer ring and
  `#f5222d` center dot. The marker follows a
  Pupil Labs-style three-layer ratio with outer/cutout about `1.63` and outer/center-dot `4.0`. For outer points, the
  marker's outer edge stays `0.02w` / `0.02h` from the screen edge; point order is randomized, and the rest screen does
  not preview the next point. The old five-point pre-calibration guide sequence has been removed; `Start` immediately
  displays the first randomized calibration point.
- Every calibration mode writes accepted samples to `cxcy2uv_samples.csv` plus flat frame files
  such as `calibration_frames/point_01_region_05_left_eye.jpg`,
  `calibration_frames/point_01_region_05_right_eye.jpg`,
  `calibration_frames/point_01_region_05_scene.jpg`,
  `calibration_frames/point_01_region_05_left_eye_annotated.jpg`,
  `calibration_frames/point_01_region_05_right_eye_annotated.jpg`, and
  `calibration_frames/point_01_region_05_scene_annotated.jpg`.
- After the last manually accepted point, scene marker centers are resolved and the saved eye frames remain available
  for labeling/model updates. Pupil-derived mapping is deferred until live/offline inference is re-enabled.
- Recording keeps eye MJPEG files as raw UVC streams. It copies `xdc_lite_eye_fisheye_calibration.yaml` only when a
  Lite Eye is active; Pro-only outputs have no calibration copy and record `calibration_asset=none` in
  `undistort_meta.txt`.
- Output directories use the enumerated camera model before the timestamp (`lite-YYMMDD-HHMMSS...` or
  `pro-YYMMDD-HHMMSS...`); mixed eye models use `lite-pro-`, and scene-only recordings use `scene-`.
- `stability.csv` is removed; video timestamp files use `*_timestamps.csv`.
