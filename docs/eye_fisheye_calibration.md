# XDC-Lite Eye Fisheye Calibration

This calibration applies only to XDC-Lite Eye cameras. Runtime parameters are stored in
`assets/xdc_lite_eye_fisheye_calibration.yaml`. XDC-Pro Eye cameras do not load or apply this asset.

Parameter sources:

- Right Eye: `C:\Users\yfson\Documents\Codespace\ET-YOLO\records\USB 2.0 Camera-260803-184031_calibration`
- Left Eye: `C:\Users\yfson\Documents\Codespace\ET-YOLO\records\USB 2.0 Camera-260803-185824_calibration`

Both profiles use the OpenCV fisheye model at `640x480`:

- `camera_matrix`
- `distortion_coefficients`
- `new_camera_matrix_balance_0`
- reprojection summary values

Runtime preview/manual labeling uses `camera_matrix` as the undistorted output projection focal length and keeps the
full `640x480` frame. This keeps the central pupil scale close to the raw camera image; `new_camera_matrix_balance_0`
remains in the asset for offline tools that need the wider balance-0 view.

Application order:

- Right Eye: undistort with the `right_eye` fisheye profile.
- Left Eye: undistort with the `left_eye` fisheye profile, then rotate 180 degrees.

Runtime behavior:

- Eye preview frames are fisheye-undistorted with the original calibration focal length, rotated 180 degrees for Left
  Eye, kept at the full `640x480` image size, then scaled to the preview panel.
- Manual calibration snapshots use the same preview transform output. When both eye cameras are active, each point
  saves both `*_left_eye.jpg` and `*_right_eye.jpg`; Left Eye images are already undistorted, rotated 180 degrees, and
  kept at the full `640x480` size.
- Post-calibration YOLO pupil detection runs on those saved transformed eye images, so fitted pupil centers and
  left/right `cxcy2uv` mappings live in the full `640x480` preview coordinate space.
- Recorded Lite Eye `Left Eye.mjpeg` and `Right Eye.mjpeg` files remain raw UVC/MJPEG fisheye streams.
- Each recording or calibration output directory with at least one active Lite Eye receives
  `xdc_lite_eye_fisheye_calibration.yaml` and `undistort_meta.txt` so offline labeling, replay, or training scripts can
  apply the same transforms deterministically. Pro-only outputs do not copy the Lite asset.

Offline processing should read `undistort_meta.txt` first. For a Lite Eye stream, treat the recorded MJPEG as raw
fisheye input and apply the per-eye profile from the copied `xdc_lite_eye_fisheye_calibration.yaml`; for the Left Eye,
rotate 180 degrees only after undistortion. Do not apply a center crop when reproducing the current
preview/manual-labeling frames. For a Pro Eye stream, do not apply these distortion parameters.
