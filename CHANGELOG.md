# Changelog

## 2026-09-02

- Changed scene calibration-marker detection from grayscale to the red channel, matching the red `#f5222d` center dot
  and preventing low-exposure edge points from failing the concentric-circle check.

## 2026-06-11

- Eye device selection now includes USB bus/address in the device identity. Two identical eye-camera models can be assigned to left/right channels, while the same physical USB device is still blocked from both channels.
- Calibration recording now writes one continuous set of channel files in the calibration folder, plus one `stability.csv` for all points with per-point and session timing. Point ordering, automatic stability-based advancement, gap display, and final auto-exit behavior are unchanged.
- Right-eye preview is no longer rotated 180 degrees; left-eye preview remains rotated.

## 2026-06-01

- Added a `Dominant Eye` selector above the eye action buttons. Disabled eye capture channels cannot be selected, and calibration stability is judged only from the explicitly selected dominant-eye image stream.
- Added `dominant_eye` to calibration `meta.txt`; `diff_active_eye` now records the same explicit selection.

## 2026-05-31

- Added camera mode and device selection:
  - Scene camera: `1920x1080@30` or `1280x720@30`.
  - Eye camera: `640x480@240` via descriptor `640x480@24`; the unstable `320x240@480` override path was retired, and `USB 2.0 Camera` `320x240@120` is supported as a second eye model.
  - Scene preview is `1080x720` with scene resolution, subject ID, save directory, and browse controls on the same row below it. Left and right eye previews are `320x240`, stacked vertically, rotated 180 degrees, and each has its own device selector.
  - Eye action buttons are below the right-eye selector in a 2x2 grid: refresh devices, swap devices, calibrate, and record/stop.
- Added `Disabled` to the Scene, Left Eye, and Right Eye capture-channel selectors. Disabled channels are not bound to a camera and do not create recording files; calibration is available only when Scene plus at least one eye channel are enabled.
- Changed calibration output to one calibration folder containing `meta.txt` plus 12 point subfolders. Each point folder records enabled channels using `Scene.mjpeg`, `Left Eye.mjpeg`, `Right Eye.mjpeg`, and timestamp CSV files.
- Updated calibration flow to start with a 10-second initial point sequence: center, top-left tag center, top-right tag center, bottom-right tag center, and bottom-left tag center. Each white target uses the same breathing marker style as later calibration points and is shown for one complete 2-second marker cycle before the 12 automatic point segments begin.
- Initially adjusted the eye stability rule to `diff_mean_norm <= 0.010` for 0.50 seconds using a target-FPS-derived frame-count step; this was later replaced by the timestamp-window implementation below after Eye timestamp analysis showed unreliable delivered FPS.
- Restored the calibration point breathing animation and matched the point/tag layout to `C:\Users\yfson\Desktop\calibration.html`: 4x4 point grid, tags at `0.20 * screen_height`, and `0.03 * screen_height` margins.
- Removed AprilTag detection and the `id=49` calibration exit path. During the 2.0-second rest, only the next point's four tags are displayed; no marker, rest text, or positioning cue is shown. After point 12 completes, calibration exits directly.

### Capture and image-noise investigation

- Investigated calibration output `C:\Users\yfson\Videos\260531-100137-c`, recorded with eye mode `320x240`, descriptor `48 fps`, target override `480 fps`, and `diff_frame_step=240`.
- Strict Eye timestamp analysis across all 12 point segments showed `63.935713 s` of data, `16,205` delivered callback intervals, and an application-level callback rate of `253.458 fps`, not the configured `480 fps`.
- Eye `sequence` advanced by `27,340` frames over the same data, equivalent to `427.617 fps`; only `59.27%` of complete frames were delivered to the application callback. The missing frames were `11,135` sequence skips, all observed as `sequence +2` jumps, with no larger sequence gaps.
- Scene timestamps remained stable at about `30 fps` with no sequence jumps, so the observed loss is specific to the Eye stream path.
- Diff-enabled and pre-Diff portions of the Eye segments had similar callback rates, indicating the asynchronous image-diff worker is not the main cause of the frame loss. The current bottleneck is more likely the libuvc/user-callback delivery path: libuvc publishes complete frames faster than the application callback consumes them, and its single held callback frame can be overwritten by newer complete frames.
- The current frame-count-based Diff window is therefore unreliable in `320x240@480` mode. With only about `253 fps` delivered to the application, `diff_frame_step=240` corresponds to roughly `0.95 s` between compared callback frames instead of the intended `0.50 s`. Future stability detection should use timestamp-based windows rather than target-FPS-derived frame counts.
- Initial timestamp inspection also showed that the Eye stream's sequence-rate behavior can shift within a long point segment, roughly between `413 fps` and `480 fps`, while delivered callback timing stays near `4 ms` per frame with occasional sub-`0.1 ms` paired callbacks. This reinforces that callback timestamps alone describe delivered-frame timing, not the true device production cadence.
- Image-noise handling remains unresolved. The next calibration logic should explicitly test denoised grayscale variants, such as light spatial smoothing, temporal statistics over a timestamped window, and possibly a center/eye-region ROI, before replacing the current whole-frame trimmed-mean Diff rule. The key open issue is separating pupil motion from eyelid, glint, sensor noise, and other unrelated structures.

### Calibration stability implementation update

- Replaced the target-FPS-derived frame-count Diff step with a timestamp-based `0.50 s` eye-image window. The detector now searches history by callback timestamp and requires the actual window span to stay within `0.45-0.65 s`.
- Added light image denoising before Diff: eye frames are converted to grayscale, resized to `160 px` wide, and filtered with a `3x3` box filter.
- Changed the primary stability metric from whole-image Diff to denoised center-ROI Diff over the centered `70%` of the downsampled eye image. Whole-image Diff remains as a guard against large blink/occlusion/global changes.
- Added data-quality checks to stability decisions, including minimum delivered FPS and minimum delivered frames inside the timestamp window.
- Expanded timestamp CSV output with UVC capture time, sequence delta, callback interval, and capture interval columns.
- Added per-calibration-point `stability.csv` diagnostics containing window span, delivered FPS, sequence FPS, center/full Diff values, data-quality state, stable seconds, and final stable decision.
- Retired the unstable `320x240` descriptor `48 fps` -> target `480 fps` override path from the Qt UI after timestamp analysis showed poor callback delivery. The default eye mode remains `640x480` descriptor `24 fps` -> target `240 fps`, and `uvc_smoke` now validates the additional `USB 2.0 Camera` `320x240@120` model.
