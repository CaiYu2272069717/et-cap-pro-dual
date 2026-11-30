# ET-Cap Pro Dual (Windows Eye-Tracking Acquisition)

Windows C++/Qt6 acquisition application combining the **XDCLAB-Lite V2** dark UI (`pye3d` 3D eye model, binocular gaze, QML calibration guide, `.xdc` packaging & playback) with **MobileNetV3-LRASPP** pupil segmentation (DirectML GPU + ONNX Runtime CPU fallback) and zero-copy native DirectShow / `libuvc` high-speed capture.

## Supported Hardware Kits

Three hardware kits are strictly isolated by USB VID/PID so multiple kits plugged into the same PC never cross-pair, and built-in laptop webcams are automatically excluded:

| Kit | Scene Camera (RGB) | Eye Camera(s) (IR) | Mode & Pupil Model |
| :--- | :--- | :--- | :--- |
| **Pro V2** (`prov2`, 1-to-3 Pro) | `0BDE:B740` (1920×1080 @ 30) | `0BDE:C0A1` (Left) + `0BDE:C0A2` (Right), ~240 fps | Binocular · Master-First sync ordering · `assets/xdc_pro_lraspp.onnx` |
| **Pro V1** (`prov1`, Dual-USB) | `0EDC:2B10` (1920×1080 @ 30) | `0BDE:8076` (Right Eye only), ~240 fps | Monocular right eye · No master-wait · `assets/xdc_pro_lraspp.onnx` |
| **3-USB Lite** (`lite`) | `10BB:2B08` (1920×1080 @ 30) | `0C45:6366` × 2 (`640×480 @ 30` or `320×240 @ 120` center-crop) | Binocular · Fisheye undistortion · `assets/xdc_lite_lraspp.onnx` |

The desktop app detects connected kits at startup and while the capture page is open. It starts preview when the cameras for the selected mode are present. If several kits are ready, the initial priority is `Pro V2 > Pro V1 > Lite`; a kit already connected takes precedence. The app does not automatically switch kits while recording or calibrating. **Camera Settings** still offers manual kit selection, a return to automatic detection, a Lite 120 fps option, and raw uncalibrated recording.

## Architecture Overview

- **Frontend (`src/experience_window.*`, `qml/`)**: Qt6 Widgets + Qt Quick QML calibration guide, 9-point 3D gaze calibration, `pye3d` 3D eye modeling, `.xdc` archive playback, and post-recording quality summary toast.
- **Pupil Segmentation (`src/lraspp_pupil_detector.*`, `src/near_eye_preview_processor.*`)**: MobileNetV3-LRASPP (320×240 ImageNet-normalized input, ellipse fitting from binary mask + `pupil_quality.h`). Runs on DirectML GPU (~1.8 ms/frame) with automatic ONNX Runtime CPU fallback, plus a 32-slot decoded-gray cache to keep 240 fps preview CPU usage low.
- **Capture & Async Recorder (`src/camera_capture.*`, `src/native_dshow_backend.*`, `src/async_recorder.*`)**:
  - Zero-copy COM DirectShow (`dshow_native`, default — no WinUSB driver required) and 32-slot `libuvc` fallback.
  - Per-channel 256-slot non-blocking ring buffer writing raw MJPEG + 13-column `*_timestamps.csv` (unified monotonic host clock + UTC wall time + byte offsets + overflow/error flags).
  - Automatic `session_meta.json`, `calibration_report.json` (fit Mean/RMS/P95/Max + LOOCV px/deg + per-point errors), and `quality_report.json` (`overall_grade`, per-channel FPS/stalls/overflow/write integrity, `usability`, and `calibration` summary).

## Development Environment & Build

### Prerequisites (Windows 10/11 x64)
1. **Visual Studio 2022** (or Build Tools 2022) with *Desktop development with C++* (MSVC x64 + Windows SDK + CMake + Ninja).
2. **Conda / Miniforge** environment containing **Qt 6** (`qt6-main`, Widgets/Svg/Qml/Quick), **OpenCV**, **Ninja**, **CMake**, and **Python 3.11**:
   ```powershell
   conda create -y -n etcap -c conda-forge python=3.11 qt6-main opencv ninja cmake
   ```
   Set `ETCAP_QT_ENV` (or activate the Conda env) to point scripts to your environment prefix if it is not at `D:\xdclab-env\env`:
   ```powershell
   setx ETCAP_QT_ENV "C:\path\to\your\conda\envs\etcap"
   ```

### Build (Release)
`scripts\build_windows.ps1` automatically downloads and SHA-256 verifies pinned ONNX Runtime DirectML x64 binaries into `.deps/` on first build:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts\build_windows.ps1 -Configuration Release
```

Or double-click `重新编译.bat`.

### Run Automated Tests (23 CTests + 4 Python Quality Tests)

```powershell
$envPath = if ($env:ETCAP_QT_ENV) { $env:ETCAP_QT_ENV } else { "D:\xdclab-env\env" }
$env:PATH = "$PWD\build\bin;$envPath\Library\bin;$envPath\Library\lib\qt6\bin;$envPath;$env:PATH"
$env:QT_PLUGIN_PATH = "$envPath\Library\lib\qt6\plugins"
$env:QML2_IMPORT_PATH = "$envPath\Library\lib\qt6\qml"
$env:QT_QUICK_BACKEND = "software"

ctest --test-dir build --output-on-failure --timeout 45
python scripts\analyze_session_quality.py --run-unit-tests
```

## Running the App

Use the convenience `.bat` launchers in the repo root (or `scripts\run_ui.ps1`):

| Launcher / Command | Purpose |
| :--- | :--- |
| `启动采集软件.bat` | Auto-detect kit (`Pro V2 > Pro V1 > Lite`) |
| `启动采集软件-ProV1.bat` / `-ProV2.bat` | Lock to Pro V1 (single right eye 240 fps) or Pro V2 (binocular 240 fps) |
| `启动采集软件-Lite30.bat` / `-Lite120.bat` | Lock to 3-USB Lite 30 fps or 120 fps (1:1 center-crop undistortion) |
| `启动采集软件-原片直录.bat` | Launch with `--allow-raw-record` (record raw streams without 9-point calibration) |
| `运行双设备压测.bat` | Run native DirectShow multi-stream capture smoke & quality check |
| `打包独立发布版.bat` / `打包安装程序EXE.bat` | Build standalone portable bundle (`dist\ET-Cap-Portable`) or Inno Setup `.exe` installer |

### Key CLI Flags & Environment Variables
- `--kit auto|prov1|prov2|lite`: Override automatic kit selection.
- `--lite-120fps` / `ETCAP_LITE_EYE_120FPS=1`: Switch 3-USB Lite eye cameras to `320×240 @ 120 fps`.
- `--allow-raw-record`: Allow recording raw video streams before calibration.
- `--require-license` / `ETCAP_REQUIRE_LICENSE=1`: Re-enable RSA offline license verification (bypassed by default in dev builds).
- `ETCAP_CAPTURE_BACKEND=dshow_native|libuvc|auto`: Select capture transport.
- `ETCAP_ONNX_BACKEND=cpu`: Force ONNX Runtime CPU EP fallback instead of DirectML GPU.

## Session Output & Offline Quality Analysis

Each recording session outputs:
- `*.xdc`: Self-contained playback archive.
- `Scene.mjpeg`, `Left Eye.mjpeg`, `Right Eye.mjpeg` + 13-column `*_timestamps.csv` (preserved alongside `.xdc`).
- `data.csv`: 98-column scene-aligned gaze, 2D pupil, and 3D eye model output.
- `session_meta.json`, `calibration_report.json` (+ `*-calibration-report.png`), `quality_report.json`, and self-contained visual `quality_report.html`.

Run offline session audit (supports both loose CSV directories and `.xdc` archives):

```powershell
python scripts\analyze_session_quality.py "D:\path\to\session_dir"
```
