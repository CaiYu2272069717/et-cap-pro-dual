#include "eye_channel_auto_assignment.h"

#include <QCryptographicHash>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

namespace {

void require(bool condition, const char *message) {
  if (!condition) {
    std::cerr << message << '\n';
    std::exit(1);
  }
}

etcap::EyeChannelPrediction prediction(etcap::EyeChannelSide side, bool valid = true) {
  return etcap::EyeChannelPrediction{side, side == etcap::EyeChannelSide::Left ? 1.0F : -1.0F,
                                     valid};
}

void testKeepsConsistentAssignment() {
  etcap::EyeChannelAssignmentDecider decider({4, 10, 0.75});
  for (int index = 0; index < 4; ++index) {
    decider.observe(etcap::EyeChannelStream::CurrentLeft,
                    prediction(etcap::EyeChannelSide::Left));
    decider.observe(etcap::EyeChannelStream::CurrentRight,
                    prediction(etcap::EyeChannelSide::Right));
  }
  require(decider.decision() == etcap::EyeChannelAssignmentDecision::Keep,
          "consistent current roles must be retained");
}

void testSwapsReversedAssignment() {
  etcap::EyeChannelAssignmentDecider decider({4, 10, 0.75});
  for (int index = 0; index < 4; ++index) {
    decider.observe(etcap::EyeChannelStream::CurrentLeft,
                    prediction(etcap::EyeChannelSide::Right));
    decider.observe(etcap::EyeChannelStream::CurrentRight,
                    prediction(etcap::EyeChannelSide::Left));
  }
  require(decider.decision() == etcap::EyeChannelAssignmentDecision::Swap,
          "consistently reversed roles must be swapped");
}

void testRejectsUnstableEvidence() {
  etcap::EyeChannelAssignmentDecider decider({4, 6, 0.75});
  for (int index = 0; index < 6; ++index) {
    decider.observe(etcap::EyeChannelStream::CurrentLeft,
                    prediction(index % 2 == 0 ? etcap::EyeChannelSide::Left
                                              : etcap::EyeChannelSide::Right));
    decider.observe(etcap::EyeChannelStream::CurrentRight,
                    prediction(index % 2 == 0 ? etcap::EyeChannelSide::Right
                                              : etcap::EyeChannelSide::Left));
  }
  require(decider.decision() == etcap::EyeChannelAssignmentDecision::Inconclusive,
          "unstable evidence must not trigger a swap");
}

void testIgnoresLowConfidenceVotes() {
  etcap::EyeChannelAssignmentDecider decider({2, 3, 1.0});
  for (int index = 0; index < 3; ++index) {
    decider.observe(etcap::EyeChannelStream::CurrentLeft,
                    prediction(etcap::EyeChannelSide::Unknown, false));
    decider.observe(etcap::EyeChannelStream::CurrentRight,
                    prediction(etcap::EyeChannelSide::Unknown, false));
  }
  require(decider.validSamples(etcap::EyeChannelStream::CurrentLeft) == 0 &&
              decider.validSamples(etcap::EyeChannelStream::CurrentRight) == 0 &&
              decider.decision() == etcap::EyeChannelAssignmentDecision::Inconclusive,
          "low-confidence predictions must not become side votes");
}

void testPupilQualityContinuityGate() {
  etcap::EyeChannelPupilQualityGate gate;
  require(!gate.observe(10U, 1.00, true) &&
              !gate.observe(11U, 1.25, true) &&
              gate.observe(12U, 1.50, true),
          "three quality-accepted samples spanning 0.5 seconds must open the gate");
  require(gate.stable() && gate.acceptedSamples() == 3 &&
              gate.stableSeconds() >= 0.50,
          "the quality gate must report its accepted run");
  require(gate.observe(12U, 9.00, false),
          "re-reading one processed frame must not alter its quality decision");

  require(!gate.observe(13U, 1.60, false) && !gate.stable() &&
              gate.acceptedSamples() == 0,
          "one rejected pupil result must reset the continuous quality run");
  require(!gate.observe(14U, 2.00, true) &&
              !gate.observe(15U, 2.25, true),
          "elapsed time alone must not open the gate without enough processed samples");
  require(gate.observe(16U, 2.50, true),
          "a new continuous accepted run must open after enough samples and time");

  gate.reset();
  require(!gate.observe(20U, 5.00, true) &&
              !gate.observe(21U, 4.00, true) &&
              gate.acceptedSamples() == 1,
          "a backwards timestamp must begin a new quality run");
  require(!gate.observe(22U, 4.50, true) && gate.acceptedSamples() == 1,
          "a long gap between processed samples must break quality continuity");
}

void testLoadsGeneratedModel() {
  const std::filesystem::path modelPath =
      std::filesystem::path(ETCAP_SOURCE_DIR) / "config" /
      etcap::kLiteEyeChannelClassifierModelFileName;
  const std::filesystem::path reportPath =
      std::filesystem::path(ETCAP_SOURCE_DIR) / "config" /
      etcap::kLiteEyeChannelClassifierReportFileName;
  etcap::LiteEyeChannelClassifier classifier;
  std::string error;
  require(classifier.load(modelPath, &error), error.c_str());
  require(classifier.loaded() && classifier.descriptorCount() == 3072,
          "generated model must expose the expected central eye-region descriptor");
  const etcap::EyeChannelPrediction empty = classifier.classify(QImage{}, &error);
  require(!empty.valid && !empty.pupilQualityAccepted &&
              empty.side == etcap::EyeChannelSide::Unknown && !error.empty(),
          "empty images must remain unknown");

  QFile modelFile(QString::fromStdString(modelPath.string()));
  require(modelFile.open(QIODevice::ReadOnly), "generated model must be readable");
  const QByteArray modelBytes = modelFile.readAll();
  const QByteArray modelSha256 =
      QCryptographicHash::hash(modelBytes, QCryptographicHash::Sha256).toHex();

  QFile reportFile(QString::fromStdString(reportPath.string()));
  require(reportFile.open(QIODevice::ReadOnly), "generated report must be readable");
  QJsonParseError parseError;
  const QJsonDocument reportDocument = QJsonDocument::fromJson(reportFile.readAll(), &parseError);
  require(parseError.error == QJsonParseError::NoError && reportDocument.isObject(),
          "generated report must be valid JSON");
  const QJsonObject report = reportDocument.object();
  const QJsonObject exported = report.value(QStringLiteral("export")).toObject();
  const QJsonObject validation =
      report.value(QStringLiteral("end_to_end_group_validation")).toObject();
  require(report.value(QStringLiteral("format")).toString() == QStringLiteral("ECP1"),
          "generated report must describe the ECP1 model format");
  require(exported.value(QStringLiteral("model_bytes")).toInteger() == modelBytes.size(),
          "report model size must match the tested model artifact");
  require(exported.value(QStringLiteral("sha256")).toString().toLatin1() == modelSha256,
          "report SHA-256 must match the tested model artifact");
  const double releaseThreshold =
      report.value(QStringLiteral("minimum_end_to_end_accuracy")).toDouble();
  require(releaseThreshold >= 0.9 &&
              validation.value(QStringLiteral("mean_keep_accuracy")).toDouble() >=
                  releaseThreshold &&
              validation.value(QStringLiteral("mean_reversed_swap_accuracy")).toDouble() >=
                  releaseThreshold,
          "held-out runtime-policy keep/swap accuracy must satisfy the release threshold");
  require(validation.value(QStringLiteral("no_eye_never_swapped")).toBool(false),
          "held-out no-eye material must never trigger an automatic swap");
}

void testOncePerHardwareConnectionSession() {
  using Action = etcap::EyeChannelAutoAssignmentSessionAction;
  using Phase = etcap::EyeChannelAutoAssignmentPhase;

  etcap::EyeChannelAutoAssignmentSession session;
  session.beginApplicationSession(true);
  require(session.phase() == Phase::WaitingForHardware && !session.finished(),
          "a new application session must wait for the near-eye hardware");
  require(session.setHardwareConnected(true) == Action::None &&
              session.phase() == Phase::WaitingForStablePupils,
          "initial hardware discovery must arm the stability gate");
  require(session.observeStablePupils(false) == Action::None &&
              session.observeStablePupils(true) == Action::StartRound &&
              session.phase() == Phase::Collecting,
          "classification must start only after both pupils pass the stability gate");

  require(session.cancelForPipelineRestart() == Action::CancelRound &&
              session.phase() == Phase::WaitingForStablePupils,
          "an internal processor restart must cancel, but not resolve, the round");
  require(session.observeStablePupils(true) == Action::StartRound,
          "a restarted processor may begin again after a new stable interval");
  session.markDecision(etcap::EyeChannelAssignmentDecision::Keep);
  require(session.phase() == Phase::Completed && session.finished() &&
              session.resolvedForConnection(),
          "a keep decision must latch the current hardware connection as resolved");
  require(session.cancelForPipelineRestart() == Action::None &&
              session.observeStablePupils(false) == Action::None &&
              session.observeStablePupils(true) == Action::None,
          "successful sessions must ignore later frames and internal restarts");

  require(session.setModeEnabled(false) == Action::None &&
              session.phase() == Phase::Disabled &&
              session.setModeEnabled(true) == Action::None &&
              session.phase() == Phase::Completed,
          "temporarily disabling binocular mode must preserve a successful latch");
  require(session.setHardwareConnected(false) == Action::None &&
              session.phase() == Phase::WaitingForHardware &&
              !session.resolvedForConnection(),
          "physical removal must clear the successful connection latch");
  require(session.setHardwareConnected(true, true) == Action::None &&
              session.phase() == Phase::WaitingForStablePupils &&
              session.observeStablePupils(true) == Action::StartRound,
          "reconnection must arm one new automatic assignment round");

  session.markDecision(etcap::EyeChannelAssignmentDecision::Inconclusive);
  require(session.phase() == Phase::WaitingForNewStableEpisode &&
              session.observeStablePupils(true) == Action::None,
          "an inconclusive decision must not loop on the same stable pose");
  require(session.observeStablePupils(false) == Action::None &&
              session.phase() == Phase::WaitingForStablePupils &&
              session.observeStablePupils(true) == Action::StartRound,
          "an inconclusive decision may retry only after stability is lost and reacquired");
  require(session.setHardwareConnected(false) == Action::CancelRound &&
              session.phase() == Phase::WaitingForHardware,
          "hardware removal during collection must cancel in-flight classification");

  require(session.setHardwareConnected(true, true) == Action::None &&
              session.observeStablePupils(true) == Action::StartRound,
          "replacement hardware must start unresolved");
  require(session.observeStablePupils(false) == Action::CancelRound &&
              session.phase() == Phase::WaitingForStablePupils,
          "loss of pupil stability must cancel a collecting round");
  session.markManualOverride();
  require(session.phase() == Phase::Completed && session.resolvedForConnection(),
          "a manual eye-channel override must suppress automatic reassignment");

  session.beginApplicationSession(true);
  require(session.phase() == Phase::WaitingForHardware &&
              !session.resolvedForConnection(),
          "a new process session must clear the previous process latch");
}

void testBackgroundWorkerLifecycle() {
  const std::filesystem::path modelPath =
      std::filesystem::path(ETCAP_SOURCE_DIR) / "config" /
      etcap::kLiteEyeChannelClassifierModelFileName;
  etcap::EyeChannelClassifierWorker worker;
  std::string error;
  require(worker.start(modelPath, &error), error.c_str());
  require(worker.running() && !worker.enabled(),
          "background classifier must start idle");

  worker.beginQualityProbe();
  require(worker.enabled(), "the pupil-quality probe must enable raw-frame sampling");
  QImage image(640, 480, QImage::Format_RGB32);
  image.fill(0xff202020U);
  for (std::uint32_t sequence = 1U; sequence <= 50U; ++sequence) {
    worker.submit(etcap::EyeChannelStream::CurrentLeft, sequence, image);
    worker.submit(etcap::EyeChannelStream::CurrentRight, sequence, image);
  }
  std::vector<etcap::EyeChannelClassifiedFrame> observed;
  const auto probeDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
  do {
    std::vector<etcap::EyeChannelClassifiedFrame> next = worker.takeResults();
    observed.insert(observed.end(), next.begin(), next.end());
    if (observed.size() >= 2U) {
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  } while (std::chrono::steady_clock::now() < probeDeadline);
  const bool probeSawLeft =
      std::any_of(observed.begin(), observed.end(), [](const auto &result) {
        return result.stream == etcap::EyeChannelStream::CurrentLeft;
      });
  const bool probeSawRight =
      std::any_of(observed.begin(), observed.end(), [](const auto &result) {
        return result.stream == etcap::EyeChannelStream::CurrentRight;
      });
  require(probeSawLeft && probeSawRight && observed.size() <= 2U &&
              std::all_of(observed.begin(), observed.end(), [](const auto &result) {
                return std::isfinite(result.steadySeconds) &&
                       !result.prediction.pupilQualityAccepted;
              }),
          "quality probing must be timestamped, binocular, rate-limited, and reject no-eye frames");

  worker.beginRound();
  worker.submit(etcap::EyeChannelStream::CurrentLeft, 42U, image);

  observed.clear();
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
  do {
    std::vector<etcap::EyeChannelClassifiedFrame> next = worker.takeResults();
    observed.insert(observed.end(), next.begin(), next.end());
    if (!observed.empty()) {
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  } while (std::chrono::steady_clock::now() < deadline);
  require(observed.size() == 1 && observed.front().sequence == 42U &&
              observed.front().stream == etcap::EyeChannelStream::CurrentLeft,
          "background classifier must publish the submitted raw frame exactly once");

  worker.beginRound();
  for (std::uint32_t sequence = 100U; sequence <= 299U; ++sequence) {
    worker.submit(etcap::EyeChannelStream::CurrentRight, sequence, image);
  }
  observed.clear();
  const auto latestDeadline =
      std::chrono::steady_clock::now() + std::chrono::seconds(2);
  bool sawLatest = false;
  do {
    std::vector<etcap::EyeChannelClassifiedFrame> next = worker.takeResults();
    observed.insert(observed.end(), next.begin(), next.end());
    sawLatest = std::any_of(observed.begin(), observed.end(), [](const auto &result) {
      return result.sequence == 299U;
    });
    if (sawLatest) {
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  } while (std::chrono::steady_clock::now() < latestDeadline);
  require(sawLatest && observed.size() < 200,
          "latest-only queue must retain the newest frame without processing backlog");

  worker.beginRound();
  worker.submit(etcap::EyeChannelStream::CurrentLeft, 401U, image);
  worker.submit(etcap::EyeChannelStream::CurrentRight, 402U, image);
  observed.clear();
  const auto fairnessDeadline =
      std::chrono::steady_clock::now() + std::chrono::seconds(2);
  do {
    std::vector<etcap::EyeChannelClassifiedFrame> next = worker.takeResults();
    observed.insert(observed.end(), next.begin(), next.end());
    if (observed.size() >= 2U) {
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  } while (std::chrono::steady_clock::now() < fairnessDeadline);
  const bool sawLeft = std::any_of(observed.begin(), observed.end(), [](const auto &result) {
    return result.stream == etcap::EyeChannelStream::CurrentLeft && result.sequence == 401U;
  });
  const bool sawRight = std::any_of(observed.begin(), observed.end(), [](const auto &result) {
    return result.stream == etcap::EyeChannelStream::CurrentRight && result.sequence == 402U;
  });
  require(sawLeft && sawRight,
          "the background worker must service both eye streams fairly");

  worker.beginRound();
  for (std::uint32_t sequence = 500U; sequence < 600U; ++sequence) {
    worker.submit(sequence % 2U == 0U ? etcap::EyeChannelStream::CurrentLeft
                                     : etcap::EyeChannelStream::CurrentRight,
                  sequence, image);
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  std::this_thread::sleep_for(std::chrono::milliseconds(50));
  observed = worker.takeResults();
  require(observed.size() == 90U && observed.back().sequence == 599U,
          "completed results must remain bounded to the 90-attempt binocular round");

  worker.beginRound();
  worker.submit(etcap::EyeChannelStream::CurrentLeft, 700U, image);
  worker.beginRound();
  worker.submit(etcap::EyeChannelStream::CurrentLeft, 701U, image);
  std::this_thread::sleep_for(std::chrono::milliseconds(30));
  observed = worker.takeResults();
  require(!observed.empty() &&
              std::all_of(observed.begin(), observed.end(), [](const auto &result) {
                return result.sequence == 701U;
              }),
          "a cancelled in-flight generation must not publish into the next round");

  worker.cancelRound();
  worker.submit(etcap::EyeChannelStream::CurrentRight, 43U, image);
  std::this_thread::sleep_for(std::chrono::milliseconds(20));
  require(!worker.enabled() && worker.takeResults().empty(),
          "cancelled rounds must reject later frames and clear stale results");
  worker.stop();
  require(!worker.running(), "background classifier must stop cleanly");
}

} // namespace

int main() {
  testKeepsConsistentAssignment();
  testSwapsReversedAssignment();
  testRejectsUnstableEvidence();
  testIgnoresLowConfidenceVotes();
  testPupilQualityContinuityGate();
  testLoadsGeneratedModel();
  testOncePerHardwareConnectionSession();
  testBackgroundWorkerLifecycle();
  return 0;
}
