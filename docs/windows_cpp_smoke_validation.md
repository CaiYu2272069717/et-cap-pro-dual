# Windows C++ Smoke Validation

Use the focused smoke checks below for this ETCAP-Pro hardware profile:

```powershell
build\bin\uvc_smoke.exe --list
build\bin\uvc_smoke.exe --formats
build\bin\uvc_smoke.exe --scene --seconds 5
build\bin\uvc_smoke.exe --eye --seconds 5
build\bin\uvc_smoke.exe --eye-pro --seconds 5
build\bin\uvc_smoke.exe --dual --seconds 5
```

`--list` prints the capability-derived `subdevice`, `model`, exact `pupil_model`, and `distortion_calibration`. Lite
reports its model and fisheye YAML; Pro reports its model with an empty distortion-calibration field. Scene and unknown
devices intentionally report neither eye-camera asset. Subsequent format probes and capture must print the same
`using subdevice=N`; they do not perform another first-success subdevice search.

To exercise the same raw MJPEG plus per-frame timestamp write load as normal recording, use a new output directory:

```powershell
build\bin\uvc_smoke.exe --eye-pro --seconds 30 --record-dir recordings\pro-eye-timing\30s
python scripts\analyze_uvc_timestamps.py `
  "recordings\pro-eye-timing\30s\Pro Eye_timestamps.csv" `
  --mjpeg "recordings\pro-eye-timing\30s\Pro Eye.mjpeg" `
  --expected-fps 240 `
  --output "recordings\pro-eye-timing\30s\analysis.json"
```

The smoke recorder refuses to overwrite existing MJPEG or timestamp files. The analyzer reports callback-arrival jitter,
UVC capture timestamp cadence, sequence gaps, and verifies that the summed frame bytes equal the MJPEG file size.

Expected scene-camera enumeration includes:

```text
model=scene
mjpg_modes="1920x1080@30, ..."
```

Expected Lite eye-camera behavior includes the `320x240@120` detection signature, followed by the normal
`640x480@30` stream probe:

```text
model=eye-lite-30 mjpg_modes="..., 320x240@120, ..."
ctrl after descriptor probe: dwFrameInterval=333333 fps~30
frames > 0
```

Expected XDC-Pro behavior:

```text
model=eye-pro-240 mjpg_modes="..., 640x480@24, ..."
ctrl after descriptor probe: dwFrameInterval=416666 fps~24
overriding dwFrameInterval 416666 -> 41666 (240 fps)
ctrl after override probe: dwFrameInterval=41666 fps~240
fps near 240 and frames > 0
```

`--eye` automatically selects an attached supported eye camera (Lite first if both are present). Use `--eye-lite` or
`--eye-pro` to require a specific model. The Qt frontend polls the backend's latest-frame slot at 30fps while raw Pro
capture and recording continue at the delivered camera rate.

A single attached Lite or Pro Eye camera is a supported configuration: the UI enables one eye slot, leaves the other
disabled, and loads only the active camera's model. A second eye camera is not required for smoke recording or preview.

Camera classification never uses the product/friendly name. A device without one of the required enumerated MJPG
signatures remains `model=unknown`, even if its name resembles a supported camera.

Deprecated low-resolution eye modes are intentionally not tested by this variant.
