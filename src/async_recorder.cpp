#include "async_recorder.hpp"

#include <algorithm>
#include <cmath>
#include <deque>
#include <fstream>
#include <iomanip>
#include <locale>
#include <sstream>
#include <system_error>
#include <unordered_map>
#include <utility>

namespace etcap {
namespace {
// Sweep both frame arrivals and expirations. Sampling only at arrivals would
// miss empty windows during a multi-second stall. Memory is O(one second).
class SlidingWindow {
public:
  explicit SlidingWindow(double start) : firstEnd_(start + 1) {}
  void advance(double t, bool arrival, ChannelQualityStats &s) {
    bool expiredAtEnd = false;
    while (!times_.empty() && times_.front() + 1 <= t) {
      const double expiry = times_.front() + 1;
      expiredAtEnd = expiry == t;
      if (expiry > firstEnd_) observe(s);
      do { times_.pop_front(); } while (!times_.empty() && times_.front() + 1 == expiry);
      if (expiry >= firstEnd_ && expiry < t) observe(s);
    }
    if (t > firstEnd_ && !expiredAtEnd) observe(s);
    if (arrival) times_.push_back(t);
    if (t >= firstEnd_) observe(s);
  }
private:
  void observe(ChannelQualityStats &s) {
    const uint64_t n = times_.size();
    s.per_sec_min = initialized_ ? std::min(s.per_sec_min, n) : n;
    s.per_sec_max = std::max(s.per_sec_max, n);
    initialized_ = true;
  }
  std::deque<double> times_;
  double firstEnd_;
  bool initialized_ = false;
};

void jsonString(std::ostream &out, const std::string &s) {
  constexpr char hex[] = "0123456789abcdef";
  out << '"';
  for (unsigned char c : s) {
    if (c == '"' || c == '\\') out << '\\' << static_cast<char>(c);
    else if (c < 32) out << "\\u00" << hex[c >> 4] << hex[c & 15];
    else out << static_cast<char>(c);
  }
  out << '"';
}
} // namespace

AsyncChannelRecorder::~AsyncChannelRecorder() { stop(); }

void AsyncChannelRecorder::notifyWriteState(uint32_t sequence, RecorderWriteState state) {
  if (onWriteState_) {
    onWriteState_(sequence, state);
  }
}

bool AsyncChannelRecorder::start(const std::filesystem::path &path, double expectedFps, bool authoritative,
                                 RecorderWriteStateCallback onWriteState) {
  stop();
  stats_ = {};
  stats_.channel = path.stem().u8string();
  stats_.expected_fps = expectedFps;
  stats_.sequence_authoritative = authoritative;
  onWriteState_ = std::move(onWriteState);
  if (!(expectedFps > 0) || !std::isfinite(expectedFps)) return false;
  queueOverflowDrops_ = 0;
  overflowPending_ = false;
  published_ = consumed_ = 0;
  writtenFrames_.store(0, std::memory_order_relaxed);
  droppedByQueue_.store(0, std::memory_order_relaxed);
  failedWrites_.store(0, std::memory_order_relaxed);
  sequenceDiscontinuities_.store(0, std::memory_order_relaxed);
  queuedBytes_.store(0, std::memory_order_relaxed);
  done_ = false;
  std::promise<bool> opened;
  auto result = opened.get_future();
  try {
    writer_ = std::thread([this, path, opened = std::move(opened)]() mutable {
      try { writeLoop(path, opened); }
      catch (...) {
        // Disk/path/allocation failures must not terminate the capture process.
        stats_.write_integrity = false;
        stats_.grade = "FAIL";
        try { opened.set_value(false); } catch (const std::future_error &) {} // already opened
      }
    });
  } catch (const std::system_error &) { done_ = true; return false; }
  if (!result.get()) { stop(); return false; }
  return true;
}

bool AsyncChannelRecorder::enqueue(const char *data, size_t bytes, uint32_t w, uint32_t h, uint32_t seq, bool auth,
                                   double steady, double utc, double capture) {
  if (!accepting_.load(std::memory_order_acquire) || !data || !bytes) return false;
  // Only the channel's single producer and session boundary operations use
  // this mutex. Never wait for the writer, the lifecycle thread or a free slot.
  std::unique_lock<std::mutex> input(inputMutex_, std::try_to_lock);
  if (!input || !accepting_.load()) {
    return false;
  }
  if (steady < startSeconds_) {
    notifyWriteState(seq, RecorderWriteState::DroppedByQueue);
    return false;
  }
  const auto tail = published_.load(std::memory_order_relaxed);
  if (tail - consumed_.load(std::memory_order_acquire) >= kQueueCapacity) {
    ++queueOverflowDrops_;
    droppedByQueue_.fetch_add(1, std::memory_order_relaxed);
    overflowPending_ = true;
    notifyWriteState(seq, RecorderWriteState::DroppedByQueue);
    return false;
  }
  Slot &slot = ring_[tail % kQueueCapacity];
  auto &p = slot.packet;
  const auto *begin = reinterpret_cast<const uint8_t *>(data);
  p.jpeg.assign(begin, begin + bytes); // Owned copy; capacity reused on subsequent laps.
  p.width = w; p.height = h; p.sequence = seq; p.sequenceAuthoritative = auth;
  p.steadySeconds = steady; p.wallUtcSeconds = utc; p.captureSeconds = capture;
  slot.flags = overflowPending_ ? kFlagQueueOverflow : 0;
  overflowPending_ = false;
  queuedBytes_.fetch_add(bytes, std::memory_order_relaxed);
  published_.store(tail + 1, std::memory_order_release);
  // Synchronize with transition into wait when uncontended. If the writer
  // already holds its wake mutex, its bounded wait handles a missed wakeup.
  std::unique_lock<std::mutex> wake(wakeMutex_, std::try_to_lock);
  if (wake) ready_.notify_one();
  return true;
}

void AsyncChannelRecorder::finishInput() {
  if (!writer_.joinable() || done_.load()) return;
  {
    std::lock_guard<std::mutex> input(inputMutex_);
    accepting_ = false;
    endSeconds_ = nowSteadySeconds();
    done_.store(true, std::memory_order_release);
  }
  std::lock_guard<std::mutex> wake(wakeMutex_);
  ready_.notify_one();
}

void AsyncChannelRecorder::stop() {
  finishInput();
  if (writer_.joinable()) writer_.join();
}

void AsyncChannelRecorder::writeLoop(const std::filesystem::path &path, std::promise<bool> &opened) {
  if (!path.parent_path().empty()) std::filesystem::create_directories(path.parent_path());
  std::vector<char> buffer(1024 * 1024);
  std::ofstream mjpeg;
  const auto capacity = static_cast<std::streamsize>(buffer.size());
  const bool bufferInstalled = mjpeg.rdbuf()->pubsetbuf(buffer.data(), capacity) != nullptr;
  mjpeg.open(path, std::ios::binary);
  // libstdc++ expects setbuf before open; MSVC's filebuf needs an open FILE*.
  if (!bufferInstalled && mjpeg) mjpeg.rdbuf()->pubsetbuf(buffer.data(), capacity);
  auto csvPath = path.parent_path() / path.stem();
  csvPath += "_timestamps.csv";
  std::ofstream csv(csvPath);
  csv.imbue(std::locale::classic());
  csv << "frame_index,callback_steady_seconds,wall_time_seconds,uvc_capture_time_seconds,sequence,sequence_delta,"
         "callback_dt_ms,capture_dt_ms,width,height,bytes,offset_bytes,flags\n" << std::fixed << std::setprecision(6);
  if (!mjpeg || !csv) { opened.set_value(false); return; }
  startSeconds_ = nowSteadySeconds();
  SlidingWindow window(startSeconds_);
  accepting_.store(true, std::memory_order_release);
  opened.set_value(true);

  double previousTime = startSeconds_, previousCapture = 0;
  uint32_t previousSeq = 0;
  uint64_t offset = 0, head = 0;
  const double stall = stats_.expected_fps >= 60.0 ? .045 : .080;
  bool ioOk = true;
  for (;;) {
    // Acquire done BEFORE the cursor, so observing closed cannot miss a final publication.
    const bool closed = done_.load(std::memory_order_acquire);
    if (head == published_.load(std::memory_order_acquire)) {
      if (closed) break;
      std::unique_lock<std::mutex> lock(wakeMutex_);
      ready_.wait_for(lock, std::chrono::milliseconds(4), [&] { return done_.load() || head != published_.load(); });
      continue;
    }
    const auto &slot = ring_[head % kQueueCapacity];
    const auto &p = slot.packet;
    const auto bytes = p.jpeg.size();
    if (ioOk) {
      const uint32_t delta = stats_.frames ? p.sequence - previousSeq : 0;
      const double dt = p.steadySeconds - previousTime;
      const bool previousValid = p.sequenceAuthoritative ? previousCapture > 0 : previousCapture >= 0;
      const double captureDt = stats_.frames && previousValid && p.captureSeconds >= previousCapture
                                 ? (p.captureSeconds - previousCapture) * 1000 : 0;
      mjpeg.write(reinterpret_cast<const char *>(p.jpeg.data()), static_cast<std::streamsize>(bytes));
      if (!mjpeg.good()) {
        ioOk = false;
        failedWrites_.fetch_add(1, std::memory_order_relaxed);
        notifyWriteState(p.sequence, RecorderWriteState::WriteFailed);
      } else {
        csv << stats_.frames << ',' << p.steadySeconds << ',' << p.wallUtcSeconds << ',' << p.captureSeconds << ','
            << p.sequence << ',' << delta << ',' << (stats_.frames ? dt * 1000 : 0) << ',' << captureDt << ','
            << p.width << ',' << p.height << ',' << bytes << ',' << offset << ','
            << slot.flags << '\n';
        ioOk = csv.good();
        if (ioOk) {
          stats_.sequence_authoritative &= p.sequenceAuthoritative;
          if (stats_.sequence_authoritative && stats_.frames) {
            if (delta == 0 || delta >= 0x80000000u) {
              ++stats_.sequence_resets;
              sequenceDiscontinuities_.fetch_add(1, std::memory_order_relaxed);
            } else if (delta > 1) {
              stats_.sequence_missing_frames += delta - 1;
              sequenceDiscontinuities_.fetch_add(1, std::memory_order_relaxed);
            }
          }
          if (dt > stall) ++stats_.long_stall_count;
          window.advance(p.steadySeconds, true, stats_);
          ++stats_.frames;
          writtenFrames_.fetch_add(1, std::memory_order_relaxed);
          offset += bytes;
          previousTime = p.steadySeconds;
          previousCapture = p.captureSeconds;
          previousSeq = p.sequence;
          notifyWriteState(p.sequence, RecorderWriteState::Written);
        } else {
          failedWrites_.fetch_add(1, std::memory_order_relaxed);
          notifyWriteState(p.sequence, RecorderWriteState::WriteFailed);
        }
      }
    } else {
      failedWrites_.fetch_add(1, std::memory_order_relaxed);
      notifyWriteState(p.sequence, RecorderWriteState::WriteFailed);
    }
    const size_t currentQueued = queuedBytes_.load(std::memory_order_relaxed);
    queuedBytes_.store(currentQueued >= bytes ? (currentQueued - bytes) : 0, std::memory_order_relaxed);
    consumed_.store(++head, std::memory_order_release); // Release bytes only AFTER the write.
  }
  if (endSeconds_ - previousTime > stall) ++stats_.long_stall_count;
  window.advance(endSeconds_, false, stats_);
  mjpeg.close();
  csv.close();
  std::error_code ec;
  const auto size = std::filesystem::file_size(path, ec);
  stats_.write_integrity = ioOk && !mjpeg.fail() && !csv.fail() && !ec && size == offset;
  stats_.queue_overflow_drops = queueOverflowDrops_;
  stats_.duration = endSeconds_ - startSeconds_;
  stats_.effective_fps = stats_.duration > 0 ? stats_.frames / stats_.duration : 0;
  stats_.delivery_ratio = stats_.effective_fps / stats_.expected_fps;
  if (stats_.duration >= 1 && stats_.expected_fps > stats_.per_sec_min)
    stats_.per_sec_deficit_frames = static_cast<uint64_t>(std::ceil(stats_.expected_fps - stats_.per_sec_min));
  if (!stats_.write_integrity || !stats_.frames || stats_.delivery_ratio < .70) stats_.grade = "FAIL";
  else if (stats_.delivery_ratio < .90 || stats_.long_stall_count || stats_.queue_overflow_drops ||
           stats_.sequence_missing_frames || stats_.sequence_resets) stats_.grade = "WARN";
  else stats_.grade = "PASS";
}

std::string computeOverallSessionGrade(const std::vector<ChannelQualityStats> &channels) {
  if (channels.empty()) {
    return "FAIL";
  }
  bool hasWarn = false;
  for (const auto &c : channels) {
    if (c.grade == "FAIL") {
      return "FAIL";
    }
    if (c.grade == "WARN") {
      hasWarn = true;
    }
  }
  return hasWarn ? "WARN" : "PASS";
}

SessionUsabilityStats summarizeDataCsvUsability(const std::filesystem::path &dataCsvPath) {
  SessionUsabilityStats stats;
  std::ifstream in(dataCsvPath);
  if (!in) {
    return stats;
  }
  std::string headerLine;
  if (!std::getline(in, headerLine)) {
    return stats;
  }
  if (headerLine.size() >= 3 &&
      static_cast<unsigned char>(headerLine[0]) == 0xEF &&
      static_cast<unsigned char>(headerLine[1]) == 0xBB &&
      static_cast<unsigned char>(headerLine[2]) == 0xBF) {
    headerLine.erase(0, 3);
  }
  std::unordered_map<std::string, size_t> col;
  {
    std::stringstream ss(headerLine);
    std::string cell;
    size_t idx = 0;
    while (std::getline(ss, cell, ',')) {
      if (!cell.empty() && cell.back() == '\r') cell.pop_back();
      col[cell] = idx++;
    }
  }
  auto findCol = [&](const char *name) -> int {
    auto it = col.find(name);
    return it == col.end() ? -1 : static_cast<int>(it->second);
  };
  const int cPupil = findCol("pupil_detected");
  const int cEye3d = findCol("eye_model_valid");
  const int cGaze = findCol("mapped_gaze_valid");
  const int cAge = findCol("gaze_age_ms");
  if (cPupil < 0 && cEye3d < 0 && cGaze < 0) {
    return stats;
  }

  std::vector<double> ages;
  std::string line;
  while (std::getline(in, line)) {
    if (line.empty()) continue;
    ++stats.scene_frames;
    std::stringstream ss(line);
    std::string cell;
    int idx = 0;
    while (std::getline(ss, cell, ',')) {
      if (!cell.empty() && cell.back() == '\r') cell.pop_back();
      if (idx == cPupil && cell == "1") ++stats.pupil_detected_frames;
      else if (idx == cEye3d && cell == "1") ++stats.eye_model_valid_frames;
      else if (idx == cGaze && cell == "1") ++stats.mapped_gaze_valid_frames;
      else if (idx == cAge && !cell.empty()) {
        try {
          double v = std::stod(cell);
          if (std::isfinite(v)) ages.push_back(v);
        } catch (...) {}
      }
      ++idx;
    }
  }
  if (stats.scene_frames > 0) {
    stats.available = true;
    const double n = static_cast<double>(stats.scene_frames);
    stats.pupil_detected_ratio = static_cast<double>(stats.pupil_detected_frames) / n;
    stats.eye_model_valid_ratio = static_cast<double>(stats.eye_model_valid_frames) / n;
    stats.mapped_gaze_valid_ratio = static_cast<double>(stats.mapped_gaze_valid_frames) / n;
    if (!ages.empty()) {
      std::sort(ages.begin(), ages.end());
      stats.gaze_age_p50_ms = ages[ages.size() / 2];
      stats.gaze_age_p95_ms = ages[static_cast<size_t>(std::min<double>(
          static_cast<double>(ages.size() - 1), static_cast<double>(ages.size()) * 0.95))];
    }
  }
  return stats;
}

bool writeSessionMetaJson(const std::filesystem::path &dir,
                          const std::string &kit,
                          const std::string &backend,
                          const std::string &pupilModel,
                          bool binocularMode,
                          bool rawRecordingOnly,
                          const std::vector<SessionChannelMeta> &channels) {
  std::ofstream out(dir / "session_meta.json");
  if (!out) return false;
  out.imbue(std::locale::classic());
  out << std::boolalpha << std::fixed << std::setprecision(3);
  out << "{\n  \"schema_version\": 1,\n  \"kit\": "; jsonString(out, kit);
  out << ",\n  \"backend\": "; jsonString(out, backend);
  out << ",\n  \"pupil_model\": "; jsonString(out, pupilModel);
  out << ",\n  \"binocular_mode\": " << binocularMode;
  out << ",\n  \"raw_recording_only\": " << rawRecordingOnly;
  out << ",\n  \"sequence_authoritative\": " << (backend == "libuvc");
  out << ",\n  \"channels\": {";
  bool first = true;
  for (const auto &ch : channels) {
    out << (first ? "\n" : ",\n") << "    ";
    jsonString(out, ch.channel);
    out << ": {\"vid\":" << ch.vid << ",\"pid\":" << ch.pid
        << ",\"width\":" << ch.width << ",\"height\":" << ch.height
        << ",\"expected_fps\":" << ch.expected_fps
        << ",\"rotate180\":" << ch.rotate180
        << ",\"sequence_authoritative\":" << ch.sequence_authoritative
        << ",\"backend\":";
    jsonString(out, ch.backend);
    out << '}';
    first = false;
  }
  out << "\n  }\n}\n";
  out.close();
  return !out.fail();
}

bool writeSessionQualityReportJson(const std::filesystem::path &dir, const std::string &kit, const std::string &backend,
                                   const std::vector<ChannelQualityStats> &channels,
                                   const SessionUsabilityStats *usability,
                                   const CalibrationSummaryStats *calibration) {
  std::ofstream out(dir / "quality_report.json");
  if (!out) return false;
  out.imbue(std::locale::classic());
  const std::string overallGrade = computeOverallSessionGrade(channels);
  out << std::boolalpha << std::fixed << std::setprecision(6)
      << "{\n  \"overall_grade\": "; jsonString(out, overallGrade);
  out << ",\n  \"kit\": "; jsonString(out, kit);
  out << ",\n  \"backend\": "; jsonString(out, backend);
  out << ",\n  \"channels\": [";
  bool first = true;
  for (const auto &s : channels) {
    out << (first ? "\n" : ",\n") << "    {\"channel\":"; jsonString(out, s.channel);
    out << ",\"backend\":"; jsonString(out, s.backend);
    first = false;
    out << ",\"frames\":" << s.frames << ",\"duration\":" << s.duration << ",\"effective_fps\":" << s.effective_fps
        << ",\"expected_fps\":" << s.expected_fps << ",\"delivery_ratio\":" << s.delivery_ratio
        << ",\"sequence_authoritative\":" << s.sequence_authoritative << ",\"sequence_missing_frames\":";
    if (s.sequence_authoritative) out << s.sequence_missing_frames; else out << "null";
    out << ",\"sequence_resets\":" << s.sequence_resets << ",\"per_sec_min\":" << s.per_sec_min
        << ",\"per_sec_max\":" << s.per_sec_max << ",\"per_sec_deficit_frames\":" << s.per_sec_deficit_frames
        << ",\"long_stall_count\":" << s.long_stall_count << ",\"queue_overflow_drops\":" << s.queue_overflow_drops
        << ",\"write_integrity\":" << s.write_integrity << ",\"grade\":"; jsonString(out, s.grade); out << '}';
  }
  out << "\n  ]";
  if (usability != nullptr && usability->available) {
    out << ",\n  \"usability\": {"
        << "\"scene_frames\":" << usability->scene_frames
        << ",\"pupil_detected_frames\":" << usability->pupil_detected_frames
        << ",\"pupil_detected_ratio\":" << usability->pupil_detected_ratio
        << ",\"eye_model_valid_frames\":" << usability->eye_model_valid_frames
        << ",\"eye_model_valid_ratio\":" << usability->eye_model_valid_ratio
        << ",\"mapped_gaze_valid_frames\":" << usability->mapped_gaze_valid_frames
        << ",\"mapped_gaze_valid_ratio\":" << usability->mapped_gaze_valid_ratio
        << ",\"gaze_age_p50_ms\":" << usability->gaze_age_p50_ms
        << ",\"gaze_age_p95_ms\":" << usability->gaze_age_p95_ms << '}';
  }
  if (calibration != nullptr && calibration->valid) {
    out << ",\n  \"calibration\": {\"model_id\":"; jsonString(out, calibration->model_id);
    out << ",\"fit_mean_px\":" << calibration->fit_mean_px
        << ",\"fit_rms_px\":" << calibration->fit_rms_px
        << ",\"fit_max_px\":" << calibration->fit_max_px
        << ",\"loocv_mean_px\":" << calibration->loocv_mean_px
        << ",\"loocv_p95_px\":" << calibration->loocv_p95_px
        << ",\"loocv_mean_deg\":" << calibration->loocv_mean_deg
        << ",\"loocv_p95_deg\":" << calibration->loocv_p95_deg << '}';
  }
  out << "\n}\n";
  out.close();
  return !out.fail();
}

bool writeSessionQualityReportJson(const std::filesystem::path &dir, const std::string &kit, const std::string &backend,
                                   const std::vector<ChannelQualityStats> &channels) {
  return writeSessionQualityReportJson(dir, kit, backend, channels, nullptr, nullptr);
}
} // namespace etcap
