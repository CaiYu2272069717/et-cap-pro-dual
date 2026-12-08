# Changelog

## 2026-12-08

### 注视点防闪烁防重置、文件选择器左上角返回导航与软件内一键恢复原生相机驱动
- **修复注视点短暂丢帧闪烁与有机造型重置（`src/organic_gaze_overlay.h`、`src/experience_window.cpp`、`src/recording_playback_window.cpp`）**：
  - 新增 `OrganicGazeTrail::advanceMissingGaze()` 与 `displayOpacityAt()`：短暂丢瞳孔/瞬眨（`0~180 ms`）保持光圈与历史轨迹不闪烁、不清空，在 `500 ms` 内恢复有效注视点 `B` 时与 `A` 点无缝衔接出连续有机拖尾；持续丢失 `180~360 ms` 平滑淡出，`>500 ms` 后再清理重置。实时采集与回放页均已同步接入。
- **修复文件选择器左上角缺少“返回上一级”箭头（`src/dialog_theme.cpp`）**：
  - 为深色主题非原生 `QFileDialog` 的后退（`←`）、前进（`→`）、返回上一级（`↑`）、新建文件夹及视图切换按钮重绘高对比浅色 HiDPI 矢量图标并增强可见边框，将后退/前进/返回上一级箭头移至弹窗左上角（地址栏左侧），同时支持 `Alt+↑` / `Alt+←` / `Alt+→` 快捷键。
- **自动检测旧版 `WinUSB`/`libusbK` 驱动占用并支持软件内一键恢复原生 UVC 驱动（`src/camera_driver_manager.h/.cpp`、`src/experience_window.cpp`、`scripts/restore_uvc_driver.ps1`、`scripts/package_portable.ps1`、`scripts/installer.iss`）**：
  - DirectShow 未枚举到眼镜相机时自动通过 SetupAPI 检测是否存在被旧版 `libusbK`/`WinUSB`/`libusb0` 占用的 Pro/Lite 摄像头；首次检测到时主动弹出引导对话框，并在底部红条右侧显示高亮 **「一键恢复驱动」** 按钮，点击即可经 UAC 管理员授权自动卸载旧版驱动并触发系统恢复自带 `usbvideo.sys`。
  - 绿色包与安装脚本同步内置 `tools/restore_uvc_driver.ps1` 与 `恢复相机原生驱动.bat`，并消除 `camera_capture.cpp` 中每 2 秒重复刷屏的被过滤相机告警日志。
- **单元测试补充**：扩展 `et_qt_overlay_tests`（`A → 丢帧 → B` 连续轨迹与平滑淡出断言）与 `dialog_theme_tests`（左上角返回/上一级按钮可见性与图标校验）。

## 2026-12-06

### Tobii 风格注视光圈增强、3-USB Lite 兼容修复与文案统一
- **Tobii 风格带阴影空心彗星光圈（`src/organic_gaze_overlay.h`）**：
  - 新增柔和暗色投影层（Porter-Duff `source-over` 合成并保持中心透明），显著提升默认柔白圆环在浅色天空/亮背景下的可读性（实测浅色背景对比差值由 `9/255` 提升至 `65/255`）。
  - 新增采样时间新鲜度 `OrganicGazeTrail::sampleFreshness()`，凝视停顿后拖尾在 `400 ms` 内平滑消散并回弹为正圆，消除 `400 ms` 处的突兀闪没。
  - 扩大 ROI 边距消除快速眼跳边缘裁切，增强 SDF 轮廓平滑消除斜角折线感，并将低频彗星外晕改为半分辨率计算（单帧 `exp` 计算量降低约 62%）。
- **注视点颜色自定义与高保真弹窗体验优化（`src/experience_window.cpp`、`src/recording_playback_window.cpp`）**：
  - 在设置面板提供 5 个预设色块与深色主题自定义取色器（持久化并实时同步至回放页）。
  - 升级被试编号输入弹窗为高保真无边框卡片，补充占位提示与卡片投影。
- **3-USB Lite 自动识别与边界 Bug 修复（`src/camera_selection_policy.h`、`src/experience_window.cpp`）**：
  - 支持 Pro 与 3-USB Lite 自动识别（Pro 优先、已连套件粘性保持）并集成 `assets/xdc_lite_lraspp.onnx` 眼动分割模型。
  - 修复外接高清 USB 摄像头在更小总线号下抢占 3-USB Lite 前视 `10BB:2B08` 的问题。
  - 修复未连接设备前「双目模式」开关因默认 `Pro` 状态被置灰导致单眼 Lite 无法切换连接的死锁，并增加单眼 Lite 引导提示。
- **命名去 `v1` 统一与诊断/测试完善**：
  - 导出前缀统一为 `Pro` / `Lite`，同步清理界面信息面板、套件提示及打包脚本中的 `Pro V1` 残留，补充 DirectShow 非 MJPG 视频子类型诊断日志。
  - 新增亮背景暗影对比度、时间衰减拖尾与 Lite 前视防抢占回归单测，归档测试报告至 `docs/test_reports/2026-12-06_桌面端更新与Tobii注视样式测试报告.md`。

## 2026-12-05

### 录制流程精简、被试编号录入、新命名规范与单 XDC 封装
- **取消校准后二次确认栏**：移除校准完成后的“校准完成，是否开始正式录制？[是]/[否]”底部确认条；点击右上角录制按钮在已校准状态下直接开始录制，若未校准（非原始流录制模式）点击录制则直接弹出校准准备引导动画。
- **校准前录入被试编号**：在校准未激活时点击校准按钮，会先弹出深色主题「输入被试编号」输入框（自动过滤横杠与非法文件名字符），确认后再进入校准准备引导流程。
- **导出命名规范更新**：会话目录与 `.xdc` 导出文件名统一调整为 `设备+时间(精确到秒)+被试编号`（无横杠分隔，如 `prov120261205172030001.xdc`；同秒多次导出追加无横杠数字序号）。
- **单 `.xdc` 交付与内部全量附件打包**：录制封装改为先生成 `data.csv` 与质量报告后再执行打包；打包成功后目录内仅保留单个 `.xdc` 文件，其余 8 类辅助文件（`data.csv`、`calibration_mapping_report.png`、`calibration_report.json`、`calibration_samples.csv`、`calibration_result.json`、`quality_report.html`、`quality_report.json`、`session_meta.json`）均带 CRC-32 校验嵌入 `.xdc` 并记录于 `manifest.json["attachments"]`，磁盘临时散落文件自动清理（兼容旧版 `.xdc` 读取）。
- **新增 XDC 内部解包工具**：新增 `scripts/unpack_xdc.py`，支持命令行查看 `.xdc` 清单并按 CRC-32 校验无损解包其中的全部内嵌附件与数据。
- **单元测试更新**：更新 `recording_analysis_writer_tests`、`recording_packager_tests`、`experience_window_tests` 覆盖上述 4 项功能与单 XDC 打包回读校验，并修复 `experience_window_tests` 末尾 `liveErrorWindow` 复用已锁定许可实例导致的空指针崩溃。

### 轻量日志系统、崩溃检测与一键问题反馈打包
- 新增轻量日志模块（`src/app_logger.h` / `src/app_logger.cpp`），在程序启动最早阶段通过 `qInstallMessageHandler` 接管全部 Qt 日志输出，同时通过纯 C++ 回调桥接 DirectShow 原生后端日志（不引入第三方重型日志库，保持非 Qt 工具零依赖）。
- 每次启动在 `%LOCALAPPDATA%\XDCLAB\XDCLAB Eye Tracking\logs\` 新建独立日志文件，单文件达 5 MB 自动按分片滚动并保留最近 20 个文件，每次写入实时落盘防丢失。
- 全链路诊断埋点：
  - **启动环境**：记录软件版本、构建时间、Windows 版本、CPU/内存、DXGI 枚举的显卡及显存、采集后端、推理后端、屏幕拓扑及脱敏启动参数。
  - **设备枚举与能力探测**：记录 DirectShow 枚举总耗时、逐设备 `VID:PID` / `FriendlyName` / `DevicePath`、能力探测耗时、失败 `HRESULT` 及全部 MJPG 模式（无变化时自动降噪不刷屏）。
  - **设备匹配与开流协商**：记录套件认定结果、角色绑定路径（缓存命中 vs 重新枚举）、请求与实际协商模式（精确 vs 回退）、建图耗时、失败 `HRESULT`、真实首帧到达耗时（ms）及首帧超时/断流重试记录。
- 新增异常退出检测：启动写入 `session_active.json` 运行标记并挂载 Windows 未处理异常兜底，正常退出自动清理；下次启动若检测到上次异常退出，主动弹窗提示一键打包诊断日志。
- 新增界面 **“反馈问题（导出诊断包）”** 功能：
  - 在「软件信息」面板常驻入口，并在相机异常/未连接红条旁提供一键快捷按钮（正常出流自动隐藏）。
  - 内置标准 PKZIP 压缩器一键打包：本次与上次全部日志文件 + `system_info.json`（系统/显卡/枚举设备/各通道实时状态与错误）+ 最近一次录制会话元数据（跳过大体积视频）。
  - 支持桌面受 Windows 权限保护时的多级自动回退路径（桌面 → 录制目录 `feedback/` → `AppLocalData/feedback/` → 系统临时目录），导出后支持一键打开所在文件夹。

### 相机错误信息上屏与状态反馈修复
- 新增错误语义映射（`src/camera_error_policy.h`），扩展通知横幅策略（`src/connection_banner_policy.h`），将底层已生成的具体错误（首帧自检超时、MJPG 格式不匹配、`0x80070005` 无权限 / `0x8007001f` 被占用、画面中断、DirectShow `HRESULT` 等）映射为清晰中文提示。
- 将具体错误接入底部通知横幅、「相机设置」面板对应相机副行（红字提示）、左下角诊断栏以及 `liveRuntimeSummary()`，并修正 Pro V1 单右眼横幅文案。
- 修复 `refreshStatus()` 在 30 Hz 刷新周期内无条件清空 `actionFeedback_` 导致设备发现/操作提示瞬间消失的问题，拆分持续性发现反馈与带驻留时间的操作提示，并优化横幅激活时的提示排版。

### 单元测试
- 新增 `app_logger_tests`（覆盖日志捕获、按大小滚动、崩溃标记检测、ZIP 诊断包生成与过滤、相机错误语义映射与横幅拼接），并扩展 `experience_window_tests` 验证错误上屏及信息面板导出入口。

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
