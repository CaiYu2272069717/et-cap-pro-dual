#include "pye3d_core.h"

#include <charconv>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#include <opencv2/imgcodecs.hpp>

namespace {

struct Row {
  std::int64_t sequence = 0;
  int frameIndex = 0;
  double timestamp = 0.0;
  double confidence = 0.0;
  int width = 0;
  int height = 0;
  double cx = 0.0;
  double cy = 0.0;
  double majorRadius = 0.0;
  double minorRadius = 0.0;
  double thetaRadians = 0.0;
  std::string grayPath;
};

bool parseDouble(const std::string &text, double *out) {
  char *end = nullptr;
  double value = std::strtod(text.c_str(), &end);
  if (end == text.c_str() || *end != '\0' || !std::isfinite(value)) {
    return false;
  }
  *out = value;
  return true;
}

bool parseInt64(const std::string &text, std::int64_t *out) {
  const char *first = text.data();
  const char *last = text.data() + text.size();
  std::int64_t value = 0;
  auto result = std::from_chars(first, last, value);
  if (result.ec != std::errc{} || result.ptr != last) {
    return false;
  }
  *out = value;
  return true;
}

bool parseInt(const std::string &text, int *out) {
  std::int64_t value = 0;
  if (!parseInt64(text, &value) || value < std::numeric_limits<int>::min() ||
      value > std::numeric_limits<int>::max()) {
    return false;
  }
  *out = static_cast<int>(value);
  return true;
}

std::vector<std::string> splitCsvLine(const std::string &line) {
  std::vector<std::string> cells;
  std::string cell;
  bool inQuotes = false;
  for (char ch : line) {
    if (ch == '"') {
      inQuotes = !inQuotes;
    } else if (ch == ',' && !inQuotes) {
      cells.push_back(cell);
      cell.clear();
    } else {
      cell.push_back(ch);
    }
  }
  cells.push_back(cell);
  return cells;
}

bool readRows(const std::filesystem::path &path, std::vector<Row> *rows, std::string *error) {
  std::ifstream input(path);
  if (!input.is_open()) {
    *error = "could not open input CSV";
    return false;
  }

  std::string line;
  if (!std::getline(input, line)) {
    *error = "input CSV is empty";
    return false;
  }

  int lineNumber = 1;
  while (std::getline(input, line)) {
    ++lineNumber;
    if (line.empty()) {
      continue;
    }
    std::vector<std::string> cells = splitCsvLine(line);
    if (cells.size() != 12) {
      *error = "line " + std::to_string(lineNumber) + " has " + std::to_string(cells.size()) + " columns";
      return false;
    }

    Row row;
    if (!parseInt64(cells[0], &row.sequence) ||
        !parseInt(cells[1], &row.frameIndex) ||
        !parseDouble(cells[2], &row.timestamp) ||
        !parseDouble(cells[3], &row.confidence) ||
        !parseInt(cells[4], &row.width) ||
        !parseInt(cells[5], &row.height) ||
        !parseDouble(cells[6], &row.cx) ||
        !parseDouble(cells[7], &row.cy) ||
        !parseDouble(cells[8], &row.majorRadius) ||
        !parseDouble(cells[9], &row.minorRadius) ||
        !parseDouble(cells[10], &row.thetaRadians)) {
      *error = "line " + std::to_string(lineNumber) + " contains an invalid numeric value";
      return false;
    }
    row.grayPath = cells[11];
    rows->push_back(std::move(row));
  }
  return true;
}

cv::Mat readGrayFrame(const std::filesystem::path &csvPath, const std::string &grayPath) {
  if (grayPath.empty()) {
    return cv::Mat();
  }
  std::filesystem::path path(grayPath);
  if (path.is_relative()) {
    path = csvPath.parent_path() / path;
  }
  return cv::imread(path.string(), cv::IMREAD_GRAYSCALE);
}

void writeHeader(std::ostream &out) {
  out << "sequence,frame_index,timestamp,valid,status,confidence,model_confidence,"
      << "sphere_x,sphere_y,sphere_z,sphere_radius,"
      << "circle_x,circle_y,circle_z,normal_x,normal_y,normal_z,circle_radius,"
      << "diameter_3d,phi,theta,"
      << "projected_sphere_cx,projected_sphere_cy,projected_sphere_major,projected_sphere_minor,projected_sphere_theta,"
      << "ellipse_cx,ellipse_cy,ellipse_major,ellipse_minor,ellipse_theta\n";
}

void writeResult(std::ostream &out, const Row &row, const pye3d::Pye3dResult &result) {
  out << row.sequence << ','
      << row.frameIndex << ','
      << row.timestamp << ','
      << (result.valid ? 1 : 0) << ','
      << result.status << ','
      << result.confidence << ','
      << result.modelConfidence << ','
      << result.sphereCenter[0] << ','
      << result.sphereCenter[1] << ','
      << result.sphereCenter[2] << ','
      << result.sphereRadius << ','
      << result.circleCenter[0] << ','
      << result.circleCenter[1] << ','
      << result.circleCenter[2] << ','
      << result.circleNormal[0] << ','
      << result.circleNormal[1] << ','
      << result.circleNormal[2] << ','
      << result.circleRadius << ','
      << result.diameter3d << ','
      << result.phi << ','
      << result.theta << ','
      << result.projectedSphere.cx << ','
      << result.projectedSphere.cy << ','
      << result.projectedSphere.majorRadius << ','
      << result.projectedSphere.minorRadius << ','
      << result.projectedSphere.thetaRadians << ','
      << result.projectedEllipse.cx << ','
      << result.projectedEllipse.cy << ','
      << result.projectedEllipse.majorRadius << ','
      << result.projectedEllipse.minorRadius << ','
      << result.projectedEllipse.thetaRadians << '\n';
}

void replayRows(const std::filesystem::path &inputPath, const std::vector<Row> &rows,
                pye3d::Pye3dDetector *detector, std::ostream *output,
                double timestampOffset = 0.0) {
  for (const Row &row : rows) {
    pye3d::Pye3dInput input;
    input.sequence = row.sequence;
    input.timestampSeconds = row.timestamp + timestampOffset;
    input.confidence = row.confidence;
    input.width = row.width;
    input.height = row.height;
    input.ellipse.valid = true;
    input.ellipse.cx = row.cx;
    input.ellipse.cy = row.cy;
    input.ellipse.majorRadius = row.majorRadius;
    input.ellipse.minorRadius = row.minorRadius;
    input.ellipse.thetaRadians = row.thetaRadians;
    input.grayFrame = readGrayFrame(inputPath, row.grayPath);
    pye3d::Pye3dResult result = detector->updateAndDetect(input);
    if (output != nullptr) {
      writeResult(*output, row, result);
    }
  }
}

void usage() {
  std::cerr << "Usage: pye3d_replay [--warmup-input <warmup_csv>] <input_csv> <output_csv> [focal_length]\n";
}

} // namespace

int main(int argc, char **argv) {
  std::filesystem::path warmupPath;
  std::vector<std::string> positional;
  for (int index = 1; index < argc; ++index) {
    std::string argument(argv[index]);
    if (argument == "--warmup-input") {
      if (index + 1 >= argc || !warmupPath.empty()) {
        usage();
        return 2;
      }
      warmupPath = argv[++index];
      continue;
    }
    positional.push_back(std::move(argument));
  }
  if (positional.size() < 2 || positional.size() > 3) {
    usage();
    return 2;
  }

  std::filesystem::path inputPath(positional[0]);
  std::filesystem::path outputPath(positional[1]);
  double focalLength = 808.72;
  if (positional.size() == 3 && !parseDouble(positional[2], &focalLength)) {
    std::cerr << "Invalid focal length: " << positional[2] << '\n';
    return 2;
  }

  std::vector<Row> rows;
  std::string error;
  if (!readRows(inputPath, &rows, &error)) {
    std::cerr << error << '\n';
    return 1;
  }
  std::vector<Row> warmupRows;
  if (!warmupPath.empty() && !readRows(warmupPath, &warmupRows, &error)) {
    std::cerr << "warmup input " << warmupPath << ": " << error << '\n';
    return 1;
  }

  std::ofstream output(outputPath);
  if (!output.is_open()) {
    std::cerr << "could not open output CSV\n";
    return 1;
  }
  output << std::setprecision(17);
  writeHeader(output);

  pye3d::Pye3dDetector detector(pye3d::Pye3dCamera{focalLength, 640, 480}, pye3d::Pye3dConfig{});
  if (!warmupRows.empty()) {
    double warmupTimestampOffset = 0.0;
    if (!rows.empty()) {
      warmupTimestampOffset = rows.front().timestamp - warmupRows.back().timestamp - 0.001;
    }
    replayRows(warmupPath, warmupRows, &detector, nullptr, warmupTimestampOffset);
  }
  replayRows(inputPath, rows, &detector, &output);
  return 0;
}
