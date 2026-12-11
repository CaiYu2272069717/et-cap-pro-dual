#pragma once

#include "app_logger.h"
#include "application_license.h"
#include "camera_capture.h"
#include "camera_driver_manager.h"
#include "uvc_camera_profiles.hpp"

#include <QtCore/QDateTime>
#include <QtCore/QPointF>
#include <QtCore/QRectF>
#include <QtCore/QString>
#include <QtCore/QStringList>
#include <QtGui/QCloseEvent>
#include <QtWidgets/QMainWindow>

#include <functional>
#include <cstdint>
#include <memory>
#include <vector>

class AcquisitionPage;
class QDragEnterEvent;
class QDropEvent;
class QStackedWidget;
class QEvent;
class QImage;
class QShowEvent;
class QTimer;
class QWidget;

namespace etcap {
struct BinocularEyeObservation;
struct BinocularGazeModel;
struct NearEyePreviewFrame;
struct NearEyePreviewResult;
struct PupilLabsGazeUpdate;
struct PlaybackTrackingSample;
class RecordingPlaybackWindow;

[[nodiscard]] bool pupilLabsBinocularResultReady(
    bool binocularMode, const NearEyePreviewResult &result, int eyeId);
[[nodiscard]] bool pupilLabsBinocularUpdateMatchesLeftFrame(
    const PupilLabsGazeUpdate &update, const NearEyePreviewFrame &frame);

[[nodiscard]] bool recordingMappingRequired(
    bool demoMode, bool hasActiveMapping) noexcept;
[[nodiscard]] bool periodicDriverScanAllowed(
    bool active, bool demoMode, bool cameraConfigurationLocked) noexcept;
[[nodiscard]] NearEyePreviewResult demoNearEyePreviewResult(
    const PlaybackTrackingSample &tracking, const QImage &previewImage);
[[nodiscard]] bool binocularObservationPairMatchesLeftFrame(
    const PupilLabsGazeUpdate &update, const NearEyePreviewFrame &frame);
}

class ExperienceWindow final : public QMainWindow {
public:
  explicit ExperienceWindow(bool demoMode, QWidget *parent = nullptr,
                            const QString &settingsFileForTest = {},
                            const QStringList &demoRecordingPaths = {},
                            const QDateTime &currentTimeForTest = {},
                            std::shared_ptr<etcap::ApplicationLicenseGuard>
                                licenseGuard = {});
  ~ExperienceWindow() override;

  [[nodiscard]] bool openRecording(const QString &path);
  void selectHardwareKit(etcap::HardwareKit kit, bool liteHighFps = false);
  void setRawRecordingAllowed(bool allowed);
  [[nodiscard]] QString liveRuntimeSummary() const;
  void promptPreviousCrashFeedback();
  [[nodiscard]] etcap::FeedbackBundleResult exportDiagnosticFeedbackToPath(
      const QString &zipPath);

  void setChannelSnapshotErrorForTest(int role, const QString &error);
  [[nodiscard]] QString cameraRowErrorTextForTest(int role) const;
  [[nodiscard]] bool bannerFeedbackButtonVisibleForTest() const;
  [[nodiscard]] QRectF infoFeedbackButtonRectForTest() const;
  [[nodiscard]] QString actionFeedbackTextForTest() const;
  void setSubjectIdForTest(const QString &subjectId);
  [[nodiscard]] QString subjectIdForTest() const;
  void suppressSubjectIdPromptForTest(bool suppress);

  [[nodiscard]] bool applicationLockedForTest() const noexcept;
  [[nodiscard]] QString applicationLicenseWarningTextForTest() const;
  [[nodiscard]] QString applicationLockTitleForTest() const;
  [[nodiscard]] QString applicationLockDescriptionForTest() const;
  [[nodiscard]] QString applicationLockDetailForTest() const;
  void refreshApplicationLicenseForTest(const QDateTime &currentTime);
  [[nodiscard]] bool acquisitionActivationWorkStartedForTest() const;
  void setRecordingOutputRootForTest(const QString &path);
  [[nodiscard]] QString currentPageNameForTest() const;
  void openSettingsForTest();
  void resetPanelAnimationForTest();
  [[nodiscard]] bool settingsPanelOpenForTest() const;
  void openInfoForTest();
  [[nodiscard]] bool infoPanelOpenForTest() const;
  [[nodiscard]] QString softwareVersionForTest() const;
  [[nodiscard]] QString softwareBuildSummaryForTest() const;
  [[nodiscard]] QString connectedDeviceSummaryForTest() const;
  [[nodiscard]] QString recordingOutputRootForTest() const;
  [[nodiscard]] int eyePreviewScaleForTest() const;
  void setEyePreviewScaleForTest(int percent);
  void setRecordingOutputRootPersistentForTest(const QString &path);
  void setPlaybackInterruptConfirmResultForTest(int result);
  void setRecordingAnomalyForTest(std::uint64_t droppedFrames, const QString &writerError);
  [[nodiscard]] bool calibrationRunningForTest() const;
  void setCalibrationSessionDirForTest(const QString &path);
  void startRecordingForTest();
  [[nodiscard]] int gazeTrailSampleCountForTest() const;
  [[nodiscard]] std::uint64_t gazeTrailGenerationForTest() const;
  [[nodiscard]] int gazeTrailDurationMsForTest() const;
  [[nodiscard]] int gazeTrailPeakAlphaForTest() const;
  [[nodiscard]] QColor gazeColorForTest() const;
  void setGazeColorForTest(const QColor &color);
  [[nodiscard]] QRectF gazeColorSwatchRectForTest(int index) const;
  [[nodiscard]] bool infoModelSelectionVisibleForTest() const;
  [[nodiscard]] int infoPanelTopForTest() const;
  [[nodiscard]] int infoPanelHeightForTest() const;
  [[nodiscard]] QString cameraDriverPostInstallInstructionForTest() const;
  [[nodiscard]] QString binocularMappingMethodForTest() const;
  void setDeveloperModeForTest(bool enabled);
  [[nodiscard]] bool developerModeForTest() const;
  [[nodiscard]] bool deviceActionVisibleForTest() const;
  [[nodiscard]] bool devicePanelOpenForTest() const;
  [[nodiscard]] int devicePanelHeightForTest() const;
  [[nodiscard]] QString devicePanelTitleForTest() const;
  [[nodiscard]] int devicePanelSeparatorCountForTest() const;
  [[nodiscard]] qreal devicePanelSeparatorWidthForTest() const;
  [[nodiscard]] bool sceneStatusTextVisibleForTest() const;
  void openDeviceForTest();
  void setDriverDevicesForTest(std::vector<etcap::CameraDriverDeviceInfo> devices);
  void completeNativeDeviceScanForTest(std::vector<etcap::CameraDriverDeviceInfo> devices,
                                       std::vector<etcap::CameraDeviceInfo> visibleCameras);
  [[nodiscard]] QString completeRecordingPackageForTest(const QString &activePath,
                                                       const QString &finishedPath,
                                                       bool saved);
  void selectDriverDeviceForTest(const QString &key);
  [[nodiscard]] bool cameraDriverControlsVisibleForTest() const;
  [[nodiscard]] bool cameraDriverInstallAvailableForTest() const;
  [[nodiscard]] QString cameraDriverStatusForTest() const;
  [[nodiscard]] QString cameraDriverDeviceLabelForTest() const;
  [[nodiscard]] QString cameraDriverTargetVersionForTest() const;
  [[nodiscard]] QString selectedDriverDeviceKeyForTest() const;
  void suppressCameraDriverGuidanceDialogsForTest(bool suppress);
  [[nodiscard]] bool cameraDriverGuidanceRequiredForTest() const;
  void checkCameraDriverGuidanceForTest(bool manualRefresh);
  [[nodiscard]] int cameraDriverGuidancePromptCountForTest() const;
  void setCameraStreamsPausedForDriverInstallForTest(bool paused);
  [[nodiscard]] bool cameraStreamsPausedForDriverInstallForTest() const;
  void setCameraReadinessForTest(bool ready);
  [[nodiscard]] bool cameraReadinessForTest() const;
  [[nodiscard]] bool reloadDemoPlaybackForTest();
  void pauseCameraStreamsForDriverInstallForTest();
  void setCameraDriverInstallAwaitingRefreshForTest(bool awaitingRefresh);
  [[nodiscard]] bool cameraDriverInstallAwaitingRefreshForTest() const;
  void refreshDevicesForTest();
  void setCameraDevicesForTest(std::vector<etcap::CameraDeviceInfo> devices);
  void setCameraProfilesForTest(const QString &deviceKey,
                                std::vector<etcap::CameraStreamProfile> profiles);
  void selectCameraProfileForTest(int role, const QString &deviceKey, const QString &profileKey);
  [[nodiscard]] CameraSpec cameraSpecForRoleForTest(int role) const;
  [[nodiscard]] QString cameraSelectionSummaryForTest(int role) const;
  [[nodiscard]] QString cameraRowDeviceLabelForTest(int role) const;
  void setBinocularModeForTest(bool enabled);
  [[nodiscard]] bool binocularModeForTest() const;
  [[nodiscard]] bool rightEyeCameraEnabledForTest() const;
  void swapEyeChannelsForTest();
  [[nodiscard]] bool eyeChannelsSwappedForTest() const;
  void setPupilLabsBinocularModelForTest(const etcap::BinocularGazeModel &model);
  void pushPupilLabsObservationForTest(const etcap::BinocularEyeObservation &observation);
  [[nodiscard]] QString pupilLabsUpdateKindForTest() const;
  void installCalibrationModelsForTest();
  void showDisconnectedBannerForTest();
  void showCompletedMappedGazeForTest(const QPointF &point);
  void restartNearEyeProcessorForTest();
  void configureBinocularMappingArtifactsForTest(bool geometryValid,
                                                  bool cyclopeanValid);
  [[nodiscard]] bool hasAnyCalibrationArtifactForTest() const;
  void showCalibrationEyeModelFreezeFailureForTest();
  void setEyeModelSlipWarningForTest(bool leftWarning, bool rightWarning,
                                     double candidateOffsetMm,
                                     double maxCompensationMm);
  [[nodiscard]] bool recordingForTest() const;
  [[nodiscard]] QRectF recordingDurationRectForTest() const;
  [[nodiscard]] QRectF recordingStopTooltipRectForTest() const;
  [[nodiscard]] QRectF diagnosticsRectForTest() const;
  [[nodiscard]] QString diagnosticsTextForTest() const;
  [[nodiscard]] QRectF notificationBarRectForTest() const;
  [[nodiscard]] QString recordingDurationFontFamilyForTest() const;
  [[nodiscard]] int recordingDurationFontPixelSizeForTest() const;
  [[nodiscard]] QString recordingDurationTextColorForTest() const;
  [[nodiscard]] bool recordingWearerConfirmationVisibleForTest() const;
  [[nodiscard]] QString recordingWearerConfirmationTextForTest() const;
  [[nodiscard]] QString statusNotificationTextForTest() const;
  void failNextRecordingStartForTest();
  void invalidateQuadraticModelForTest();
  void showCalibrationFailureForTest();
  [[nodiscard]] QString activeCalibrationModelForTest() const;
  [[nodiscard]] QString calibrationDiagnosticsForTest() const;
  [[nodiscard]] QString calibrationStageForTest() const;
  [[nodiscard]] QString calibrationCollectionStatusForTest() const;
  void setCalibrationGateLogPathForTest(const QString &path);
  void updateCalibrationGateStatusForTest(int pointIndex, int samplesForPoint,
                                          const QString &detail);
  void setDisplaySettingForTest(int settingIndex, bool enabled);
  [[nodiscard]] bool displaySettingForTest(int settingIndex) const;
  void setOverlayOpacityForTest(int opacity);
  [[nodiscard]] int overlayOpacityForTest() const;
  [[nodiscard]] QString eyeImageSizeSettingLabelForTest() const;
  [[nodiscard]] QString nearEyeDetectionOpacitySettingLabelForTest() const;
  [[nodiscard]] QRectF saveLocationLabelRectForTest() const;
  [[nodiscard]] QRectF saveLocationAddressRectForTest() const;
  [[nodiscard]] bool saveLocationHoveredForTest() const;
  [[nodiscard]] QString saveLocationAddressColorForTest() const;
  [[nodiscard]] bool interactiveCursorIsPointingForTest() const;
  void moveAcquisitionPointerForTest(const QPointF &point);
  void clickAcquisitionAtForTest(const QPointF &point);
  void dragAcquisitionPointerForTest(const QPointF &from, const QPointF &to);
  [[nodiscard]] bool calibrationOverlayOpenForTest() const;
  [[nodiscard]] bool calibrationAnimationReadyForTest() const;
  void showScreenCalibrationPhaseForTest();
  [[nodiscard]] QString calibrationInstructionForTest() const;
  void startCalibrationFromPreparationForTest();
  [[nodiscard]] bool calibrationTargetFullScreenForTest() const;
  void cancelCalibrationForTest();
  void closeCalibrationPreparationForTest();
  [[nodiscard]] bool openRecordingForTest(const QString &path);
  [[nodiscard]] bool playbackWindowVisibleForTest() const;
  void closePlaybackForTest();
  [[nodiscard]] bool playbackImportWindowVisibleForTest() const;
  [[nodiscard]] QString playbackImportInstructionForTest() const;
  [[nodiscard]] QString playbackImportInitialDirectoryForTest() const;
  void interceptPlaybackImportForTest(bool intercept, bool succeeds = true);
  [[nodiscard]] bool dropPlaybackPathForTest(const QString &path);
  [[nodiscard]] QString lastPlaybackImportPathForTest() const;
  [[nodiscard]] QString playbackExitIconNameForTest() const;
  [[nodiscard]] QRectF playbackImportContentBoundsForTest() const;
  [[nodiscard]] int playbackToolbarActionCountForTest() const;
  [[nodiscard]] QString playbackToolbarIconNameForTest(int index) const;
  [[nodiscard]] bool playbackToolbarActionHoveredForTest(int index) const;
  void movePlaybackPointerForTest(const QPointF &point);
  void clickPlaybackAtForTest(const QPointF &point);
  void closePlaybackImportForTest();

protected:
  void changeEvent(QEvent *event) override;
  void closeEvent(QCloseEvent *event) override;
  void dragEnterEvent(QDragEnterEvent *event) override;
  void dropEvent(QDropEvent *event) override;
  void showEvent(QShowEvent *event) override;

private:
  void refreshApplicationLicense(const QDateTime &currentTime = {});
  void enterApplicationLockedMode(
      const etcap::ApplicationLicenseStatus &status);
  [[nodiscard]] bool openRecordingImpl(
      const QString &path, bool showErrorDialog,
      std::function<void(bool, const QString &)> completion = {});
  [[nodiscard]] bool confirmLeaveAcquisitionForPlayback(bool openingFile);
  bool enterPlaybackMode();
  void leavePlaybackMode();

  QStackedWidget *modeStack_ = nullptr;
  QWidget *applicationLockedPage_ = nullptr;
  AcquisitionPage *acquisitionPage_ = nullptr;
  QWidget *playbackModePage_ = nullptr;
  etcap::RecordingPlaybackWindow *playbackWindow_ = nullptr;
  QTimer *applicationLicenseTimer_ = nullptr;
  QString applicationLicenseWarningText_;
  etcap::ApplicationLicenseStatus applicationLicenseStatus_;
  std::shared_ptr<etcap::ApplicationLicenseGuard> applicationLicenseGuard_;
  bool applicationLocked_ = false;
  bool pendingLicenseLockAfterRecording_ = false;
  etcap::ApplicationLicenseStatus pendingLicenseLockStatus_;
  int playbackInterruptConfirmResultForTest_ = -1;
  QString lastPlaybackImportPathForTest_;
  bool interceptPlaybackImportForTest_ = false;
  bool interceptedPlaybackImportSucceedsForTest_ = true;
};
