# Qt UI Build And Run

This ETCAP-Pro variant uses the named conda environment `etcap`.

```powershell
conda create -y -n etcap -c conda-forge python=3.11 qt6-main opencv ninja cmake
powershell -ExecutionPolicy Bypass -File scripts\build_windows.ps1
powershell -ExecutionPolicy Bypass -File scripts\run_ui.ps1
```

The build prepares pinned ONNX Runtime DirectML x64 dependencies under `.deps/` on first use. The runtime uses the
high-performance DirectX 12 GPU and does not require CUDA or cuDNN.

The UI starts maximized and follows `Desktop 1.png` at a 1920 px width baseline. The scene preview is on the left; two stacked 4:3 eye previews are on the right above the Refresh/Switch/Calibrate/Record controls.

Supported capture modes:

- Scene: detected by enumerated `1920x1080@30 MJPG`; known batches include `0x0edc:0x2b10` and `0x10bb:0x2b08`
- Eye Lite: detected by enumerated `320x240@120 MJPG`, then captured at `640x480@30 MJPG`
- Eye Pro: detected by enumerated `640x480@24 MJPG`, then its stream interval is overridden to actual `240fps`

The app enumerates UVC format/frame/interval descriptors before assigning a camera role. Product/friendly names do not
participate in classification; they are shown only as diagnostics. VID/PID, serial, bus, address, and the enumerated
UVC subdevice identify the physical stream after its model has been classified from the advertised MJPG modes. Capture
must reopen that exact subdevice; it must not restart a `0..3` probe and silently select a different interface.

With one eye camera, `Switch` moves the active camera between `Left Eye` and `Right Eye`. With two identical cameras, `Switch` exchanges the left/right eye device binding. When both eyes are active, `Left Eye` is the default stability baseline. Inactive camera panels display `disabled`.

The eye selectors are internal and hidden; `Switch` is the user-facing control. Switching stops the detector and all
active UVC streams, updates the logical eye slots, then restores Scene followed by the active Eye stream. A successful
UVC start that produces no frames, or a later frame stall, triggers a bounded full reopen retry and eventually a clear
error instead of an indefinite `Detecting...` state. Main-window close, application quit, and destruction share one
ordered, idempotent shutdown path that joins DNN and capture threads before their owning objects are destroyed.

New recording and calibration directories are created side by side in the selected output folder, without a
`calibration` wrapper. Names take the form `lite-YYMMDD-HHMMSS-####-r` for recordings and
`lite-YYMMDD-HHMMSS-####-c` for calibrations. The program assigns the four-digit slot automatically. Pro uses `pro-`,
mixed Lite/Pro eye sessions use `lite-pro-`, and scene-only recordings use `scene-`. Friendly/product names are not
consulted for this prefix. Existing output directories are left in place.

Lite Eye preview frames use `assets\xdc_lite_eye_fisheye_calibration.yaml` for OpenCV fisheye undistortion with the original
calibration focal length. The transform order is undistort first, rotate Left Eye by 180 degrees, keep the full
`640x480` frame, then scale to the panel.
Recorded eye MJPEG files remain raw streams. An output folder receives `xdc_lite_eye_fisheye_calibration.yaml` only
when at least one active eye is Lite. Pro Eye uses no distortion correction, and a Pro-only output records
`calibration_asset=none` in `undistort_meta.txt`.

Pro capture retains and records every delivered raw MJPEG callback at up to 240fps. The UI timer runs at 30fps and
reads only the newest retained snapshot, performs the camera/eye-specific transform once, and displays that image
directly, so stale preview frames do not accumulate.

Live preview inference runs the camera-specific Lite or Pro YOLO26-Seg pupil model with ONNX Runtime DirectML. It never
substitutes the other camera's weights or legacy `best.onnx`. Runtime pupil confidence threshold is `0.25`.
Each active eye owns one background inference worker whose single-slot queue discards stale work. The exact preview
transform (Lite fisheye correction and configured Left Eye rotation) is applied before YOLO, so the green ROI/ellipse
overlay shares coordinates with the displayed frame. The panel also shows GPU/CPU backend, confidence, stability,
searching, or error state without blocking the 30fps UI refresh.
Only executable-adjacent assets are eligible (`<app>/assets/<name>`, then `<app>/<name>`), so launching the app from a
different working directory cannot substitute a same-named model. Model startup includes a zero-input forward pass and
output-contract validation. Runtime and postprocessing exceptions are converted to visible detector errors instead of
terminating the process. Set `ETCAP_ONNX_BACKEND=cpu` only for explicit OpenCV CPU fallback diagnostics.
Keep model files in `assets\`; when a new labeled model is ready, export it from the packaged checkpoint with:

```powershell
powershell -ExecutionPolicy Bypass -File scripts\export_xdc_lite_eye_pupil_yolo26seg_onnx.ps1
```

The accepted eye only decides which eye is written to the compatibility `eye_cx`/`eye_cy` columns; when both eyes pass
together, the selected dominant eye is preferred, and `Enter` / `Return` uses the selected dominant eye as its manual
override source. Point size uses three choices: 60%, 80%, and 100%. The calibration dialog supports 5-point, 9-point,
and 16-point modes; the concentric marker keeps its white outer ring and uses `#f5222d` for the center dot. For outer points, the marker's
outer edge stays `0.02w` / `0.02h` from the screen edge; point order is randomized; the rest screen is blank and does
not preview the next point. The scene marker is a Pupil Labs-style three-layer concentric marker with outer/cutout
radius ratio about `1.63` and outer/center-dot ratio `4.0`. Pressing `Start` immediately shows the first randomized
calibration point; there is no pre-calibration guide sequence. A point is accepted automatically when either active eye
passes the stability gate; `Enter` / `Return` remains a manual override. Acceptance saves the latest preprocessed
left-eye preview frame, right-eye preview frame, and scene preview frame together. After the final point, the app
resolves scene marker centers and fits pupil-derived mappings.
Output uses `cxcy2uv_samples.csv` plus flat per-point frames such as
`calibration_frames/point_01_region_05_left_eye.jpg`,
`calibration_frames/point_01_region_05_right_eye.jpg`,
`calibration_frames/point_01_region_05_scene.jpg`,
`calibration_frames/point_01_region_05_left_eye_annotated.jpg`,
`calibration_frames/point_01_region_05_right_eye_annotated.jpg`, and
`calibration_frames/point_01_region_05_scene_annotated.jpg`.
`cxcy2uv_mapping.json` stores `mappings.left_eye` and `mappings.right_eye`; either side is `null` when that camera is
inactive or has too few detections.
