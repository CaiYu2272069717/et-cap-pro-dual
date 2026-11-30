#include "pye3d_core.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <limits>
#include <map>
#include <optional>
#include <utility>
#include <vector>

#include <opencv2/imgproc.hpp>

namespace pye3d {

namespace {

bool finite(double value) {
  return std::isfinite(value);
}

std::int64_t signedFromUnsigned(std::uint64_t raw, int bits) {
  const std::uint64_t signBit = std::uint64_t{1} << (bits - 1);
  const std::uint64_t mask = bits == 64 ? std::numeric_limits<std::uint64_t>::max()
                                        : ((std::uint64_t{1} << bits) - 1);
  raw &= mask;
  if ((raw & signBit) == 0) {
    return static_cast<std::int64_t>(raw);
  }
  return -static_cast<std::int64_t>((~raw + 1) & mask);
}

struct Circle3d {
  cv::Vec3d center = cv::Vec3d(0.0, 0.0, 0.0);
  cv::Vec3d normal = cv::Vec3d(0.0, 0.0, -1.0);
  double radius = 0.0;
};

struct EllipseInternal {
  cv::Point2d center;
  double minorRadius = 0.0;
  double majorRadius = 0.0;
  double angleRadians = 0.0;
};

struct Conic {
  double A = 0.0;
  double B = 0.0;
  double C = 0.0;
  double D = 0.0;
  double E = 0.0;
  double F = 0.0;
};

struct Conicoid {
  double A = 0.0;
  double B = 0.0;
  double C = 0.0;
  double F = 0.0;
  double G = 0.0;
  double H = 0.0;
  double U = 0.0;
  double V = 0.0;
  double W = 0.0;
};

double norm3(const cv::Vec3d &value) {
  return std::sqrt(value.dot(value));
}

cv::Vec3d normalize3(const cv::Vec3d &value, const cv::Vec3d &fallback = cv::Vec3d(0.0, 0.0, -1.0)) {
  double n = norm3(value);
  if (!std::isfinite(n) || n <= 1e-12) {
    return fallback;
  }
  return value * (1.0 / n);
}

bool finiteVec3(const cv::Vec3d &value) {
  return finite(value[0]) && finite(value[1]) && finite(value[2]);
}

bool finitePoint2(const cv::Point2d &value) {
  return finite(value.x) && finite(value.y);
}

bool finiteCircle(const Circle3d &circle) {
  double normalNorm = norm3(circle.normal);
  return finiteVec3(circle.center) && finiteVec3(circle.normal) &&
         finite(normalNorm) && normalNorm > 1e-12 &&
         finite(circle.radius) && circle.radius > 0.0;
}

bool finiteReferenceCircle(const Circle3d &circle) {
  double normalNorm = norm3(circle.normal);
  return finiteVec3(circle.center) && finiteVec3(circle.normal) &&
         finite(normalNorm) && normalNorm > 1e-12 &&
         finite(circle.radius);
}

cv::Vec3d outwardCircleNormal(const cv::Vec3d &normal,
                              const cv::Vec3d &circleCenter,
                              const cv::Vec3d &sphereCenter) {
  cv::Vec3d out = normalize3(normal);
  cv::Vec3d radial = circleCenter - sphereCenter;
  if (finiteVec3(radial) && norm3(radial) > 1e-12 && out.dot(radial) < 0.0) {
    out = -out;
  }
  return out;
}

cv::Vec3d stabilizedSphereCenter(const cv::Vec3d &current,
                                 const cv::Vec3d &candidate,
                                 double deadbandMm,
                                 double gain,
                                 double maxStepMm) {
  if (!finiteVec3(current) || !finiteVec3(candidate)) {
    return current;
  }
  const cv::Vec3d delta = candidate - current;
  const double distance = norm3(delta);
  const double safeDeadband = finite(deadbandMm) ? std::max(0.0, deadbandMm) : 0.0;
  if (!finite(distance) || distance <= safeDeadband || distance <= 1e-12) {
    return current;
  }

  const double safeGain = finite(gain) ? std::clamp(gain, 0.0, 1.0) : 0.0;
  const double safeMaxStep = finite(maxStepMm) ? std::max(0.0, maxStepMm) : 0.0;
  const double step = std::min(distance * safeGain, safeMaxStep);
  if (!finite(step) || step <= 0.0) {
    return current;
  }
  return current + delta * (step / distance);
}

cv::Vec3d boundedStabilizedSphereCenter(const cv::Vec3d &current,
                                        const cv::Vec3d &candidate,
                                        const cv::Vec3d &calibrationReference,
                                        double deadbandMm,
                                        double gain,
                                        double maxStepMm,
                                        double maxCompensationMm) {
  const cv::Vec3d stabilized = stabilizedSphereCenter(
      current, candidate, deadbandMm, gain, maxStepMm);
  if (!finiteVec3(stabilized) || !finiteVec3(calibrationReference)) {
    return current;
  }
  const double safeMaxCompensation =
      finite(maxCompensationMm) ? std::max(0.0, maxCompensationMm) : 0.0;
  const cv::Vec3d offset = stabilized - calibrationReference;
  const double offsetDistance = norm3(offset);
  if (!finite(offsetDistance) || offsetDistance <= safeMaxCompensation) {
    return stabilized;
  }
  if (offsetDistance <= 1e-12 || safeMaxCompensation <= 0.0) {
    return calibrationReference;
  }
  return calibrationReference + offset * (safeMaxCompensation / offsetDistance);
}

bool validModelResult(const Pye3dResult &result) {
  if (!finiteVec3(result.sphereCenter) ||
      !finiteVec3(result.circleCenter) ||
      !finiteVec3(result.circleNormal) ||
      !finite(result.circleRadius) ||
      !finite(result.diameter3d) ||
      !finite(result.phi) || !finite(result.theta)) {
    return false;
  }

  double circleNormalNorm = norm3(result.circleNormal);
  return finite(circleNormalNorm) && std::abs(circleNormalNorm - 1.0) <= 1e-6;
}

bool physiologicallyPlausible(const Pye3dResult &result) {
  if (!validModelResult(result)) {
    return false;
  }
  double phiDegrees = result.phi * 180.0 / CV_PI;
  double thetaDegrees = result.theta * 180.0 / CV_PI;
  return -90.0 <= phiDegrees + 90.0 && phiDegrees + 90.0 <= 90.0 &&
         -80.0 <= thetaDegrees - 90.0 && thetaDegrees - 90.0 <= 80.0 &&
         -15.0 <= result.sphereCenter[0] && result.sphereCenter[0] <= 15.0 &&
         -10.0 <= result.sphereCenter[1] && result.sphereCenter[1] <= 10.0 &&
         15.0 <= result.sphereCenter[2] && result.sphereCenter[2] <= 75.0 &&
         1.0 <= result.diameter3d && result.diameter3d <= 9.0;
}

double sigmoid(double x, double baseline = 0.1, double amplitude = 500.0, double center = 0.99, double width = 0.02) {
  return baseline + amplitude * 1.0 / (1.0 + std::exp(-(x - center) / width));
}

double ellipseCircularity(const EllipseInternal &ellipse) {
  if (!finite(ellipse.minorRadius) || !finite(ellipse.majorRadius) || ellipse.majorRadius == 0.0) {
    return std::numeric_limits<double>::quiet_NaN();
  }
  return ellipse.minorRadius / ellipse.majorRadius;
}

[[maybe_unused]] cv::Point2d projectPoint(const cv::Vec3d &point, double focalLength) {
  if (!finiteVec3(point) || !finite(focalLength) || std::abs(point[2]) <= 1e-12) {
    return cv::Point2d(0.0, 0.0);
  }
  double scale = focalLength / point[2];
  return cv::Point2d(scale * point[0], scale * point[1]);
}

Pye3dEllipse toOutputEllipse(const EllipseInternal &ellipse, int width, int height) {
  Pye3dEllipse out;
  out.valid = ellipse.majorRadius > 0.0 && ellipse.minorRadius > 0.0 &&
              finite(ellipse.center.x) && finite(ellipse.center.y);
  out.cx = ellipse.center.x + width * 0.5;
  out.cy = ellipse.center.y + height * 0.5;
  out.majorRadius = ellipse.majorRadius;
  out.minorRadius = ellipse.minorRadius;
  out.thetaRadians = ellipse.angleRadians;
  return out;
}

void cart2sph(const cv::Vec3d &normal, double *phi, double *theta) {
  cv::Vec3d n = normalize3(normal);
  *phi = std::atan2(n[2], n[0]);
  *theta = std::acos(std::clamp(n[1], -1.0, 1.0));
}

cv::Vec3d sph2cart(double phi, double theta) {
  return cv::Vec3d(
      std::sin(theta) * std::cos(phi),
      std::cos(theta),
      std::sin(theta) * std::sin(phi));
}

Conic makeConic(const EllipseInternal &ellipse) {
  double ax = std::cos(ellipse.angleRadians);
  double ay = std::sin(ellipse.angleRadians);
  double a2 = ellipse.majorRadius * ellipse.majorRadius;
  double b2 = ellipse.minorRadius * ellipse.minorRadius;
  Conic conic;
  conic.A = a2 * ay * ay + b2 * ax * ax;
  conic.B = 2.0 * (b2 - a2) * ax * ay;
  conic.C = a2 * ax * ax + b2 * ay * ay;
  conic.D = -2.0 * conic.A * ellipse.center.x - conic.B * ellipse.center.y;
  conic.E = -conic.B * ellipse.center.x - 2.0 * conic.C * ellipse.center.y;
  conic.F = conic.A * ellipse.center.x * ellipse.center.x +
            conic.B * ellipse.center.x * ellipse.center.y +
            conic.C * ellipse.center.y * ellipse.center.y - a2 * b2;
  return conic;
}

Conicoid makeConicoid(const Conic &conic, const cv::Vec3d &vertex) {
  double alpha = vertex[0];
  double beta = vertex[1];
  double gamma = vertex[2];
  Conicoid out;
  out.A = gamma * gamma * conic.A;
  out.B = gamma * gamma * conic.C;
  out.C = conic.A * alpha * alpha + conic.B * alpha * beta + conic.C * beta * beta +
          conic.D * alpha + conic.E * beta + conic.F;
  out.F = -gamma * (conic.C * beta + conic.B * 0.5 * alpha + conic.E * 0.5);
  out.G = -gamma * (conic.B * 0.5 * beta + conic.A * alpha + conic.D * 0.5);
  out.H = gamma * gamma * conic.B * 0.5;
  out.U = gamma * gamma * conic.D * 0.5;
  out.V = gamma * gamma * conic.E * 0.5;
  out.W = -gamma * (conic.E * 0.5 * beta + conic.D * 0.5 * alpha + conic.F);
  return out;
}

bool finiteConicoid(const Conicoid &value) {
  return finite(value.A) && finite(value.B) && finite(value.C) && finite(value.F) &&
         finite(value.G) && finite(value.H) && finite(value.U) && finite(value.V) && finite(value.W);
}

std::optional<double> solveLinear(double a, double b) {
  if (a == 0.0) {
    if (b == 0.0) {
      return 0.0;
    }
    return std::nullopt;
  }
  double root = -b / a;
  if (!finite(root)) {
    return std::nullopt;
  }
  return root;
}

std::optional<std::array<double, 2>> solveQuadratic(double a, double b, double c) {
  if (a == 0.0) {
    auto root = solveLinear(b, c);
    if (!root) {
      return std::nullopt;
    }
    return std::array<double, 2>{*root, *root};
  }

  double det = b * b - 4.0 * a * c;
  if (!finite(det) || det < 0.0) {
    return std::nullopt;
  }

  double sqrtDet = std::sqrt(det);
  double q = -0.5 * (b + (b >= 0.0 ? 1.0 : -1.0) * sqrtDet);
  std::array<double, 2> roots{};
  roots = {q / a, c / q};

  if (!finite(roots[0]) || !finite(roots[1])) {
    return std::nullopt;
  }
  return roots;
}

std::optional<std::array<double, 3>> solveCubic(double a, double b, double c, double d) {
  if (a == 0.0) {
    auto roots = solveQuadratic(b, c, d);
    if (!roots) {
      return std::nullopt;
    }
    return std::array<double, 3>{(*roots)[0], (*roots)[1], (*roots)[1]};
  }

  double p = b / a;
  double q = c / a;
  double r = d / a;
  double u = q - (p * p) / 3.0;
  double v = r - p * q / 3.0 + 2.0 * p * p * p / 27.0;
  double j = 4.0 * u * u * u / 27.0 + v * v;
  const double maxValue = std::numeric_limits<double>::max();
  const double sqrtMax = std::sqrt(maxValue);
  const double cbrtMax = std::cbrt(maxValue);

  std::array<double, 3> roots{};
  if (b == 0.0 && c == 0.0) {
    double root = std::cbrt(-d);
    roots = {root, root, root};
  } else if (std::abs(p) > 27.0 * cbrtMax) {
    roots = {-p, -p, -p};
  } else if (std::abs(q) > sqrtMax) {
    double root = -std::cbrt(v);
    roots = {root, root, root};
  } else if (std::abs(u) > 3.0 * cbrtMax / 4.0) {
    double root = std::cbrt(4.0) * u / 3.0;
    roots = {root, root, root};
  } else if (j > 0.0) {
    double w = std::sqrt(j);
    double y = 0.0;
    if (v > 0.0) {
      y = (u / 3.0) * std::cbrt(2.0 / (w + v)) - std::cbrt((w + v) / 2.0) - p / 3.0;
    } else {
      y = std::cbrt((w - v) / 2.0) - (u / 3.0) * std::cbrt(2.0 / (w - v)) - p / 3.0;
    }
    roots = {y, y, y};
  } else {
    double s = std::sqrt(-u / 3.0);
    double t = -v / (2.0 * s * s * s);
    double k = std::acos(t) / 3.0;
    roots = {
        2.0 * s * std::cos(k) - p / 3.0,
        s * (-std::cos(k) + std::sqrt(3.0) * std::sin(k)) - p / 3.0,
        s * (-std::cos(k) - std::sqrt(3.0) * std::sin(k)) - p / 3.0};
  }

  if (!finite(roots[0]) || !finite(roots[1]) || !finite(roots[2])) {
    return std::nullopt;
  }
  return roots;
}

cv::Vec3d multiply(const cv::Matx33d &matrix, const cv::Vec3d &vector) {
  return cv::Vec3d(
      matrix(0, 0) * vector[0] + matrix(0, 1) * vector[1] + matrix(0, 2) * vector[2],
      matrix(1, 0) * vector[0] + matrix(1, 1) * vector[1] + matrix(1, 2) * vector[2],
      matrix(2, 0) * vector[0] + matrix(2, 1) * vector[1] + matrix(2, 2) * vector[2]);
}

int sign(double value) {
  return (0.0 < value) - (value < 0.0);
}

double lambdaColumnDot(const std::array<double, 3> &lambda,
                       const cv::Matx33d &matrix,
                       int colA,
                       int colB) {
  return lambda[0] * matrix(0, colA) * matrix(0, colB) +
         lambda[1] * matrix(1, colA) * matrix(1, colB) +
         lambda[2] * matrix(2, colA) * matrix(2, colB);
}

std::optional<std::array<Circle3d, 2>> unprojectEllipse(const EllipseInternal &ellipse,
                                                        double focalLength,
                                                        double circleRadius) {
  if (!finite(ellipse.center.x) || !finite(ellipse.center.y) ||
      !finite(ellipse.majorRadius) || !finite(ellipse.minorRadius) ||
      !finite(ellipse.angleRadians) || !finite(focalLength) || !finite(circleRadius) ||
      ellipse.majorRadius <= 0.0 || ellipse.minorRadius <= 0.0 ||
      focalLength <= 0.0 || circleRadius <= 0.0) {
    return std::nullopt;
  }

  Conic conic = makeConic(ellipse);
  Conicoid cone = makeConicoid(conic, cv::Vec3d(0.0, 0.0, -focalLength));
  if (!finiteConicoid(cone)) {
    return std::nullopt;
  }

  auto roots = solveCubic(
      1.0,
      -(cone.A + cone.B + cone.C),
      cone.B * cone.C + cone.C * cone.A + cone.A * cone.B - cone.F * cone.F - cone.G * cone.G - cone.H * cone.H,
      -(cone.A * cone.B * cone.C + 2.0 * cone.F * cone.G * cone.H -
        cone.A * cone.F * cone.F - cone.B * cone.G * cone.G - cone.C * cone.H * cone.H));
  if (!roots) {
    return std::nullopt;
  }

  std::array<double, 3> lambda = *roots;
  if (!finite(lambda[0]) || !finite(lambda[1]) || !finite(lambda[2]) ||
      lambda[1] <= 0.0 || lambda[2] >= 0.0 ||
      std::abs(lambda[0] - lambda[2]) <= 1e-12) {
    return std::nullopt;
  }

  double nTerm = (lambda[1] - lambda[2]) / (lambda[0] - lambda[2]);
  double lTerm = (lambda[0] - lambda[1]) / (lambda[0] - lambda[2]);
  if (!finite(nTerm) || !finite(lTerm) || nTerm < -1e-12 || lTerm < -1e-12) {
    return std::nullopt;
  }
  double n = std::sqrt(std::max(0.0, nTerm));
  double m = 0.0;
  double l = std::sqrt(std::max(0.0, lTerm));

  cv::Matx33d T1;
  for (int col = 0; col < 3; ++col) {
    double t1 = (cone.B - lambda[col]) * cone.G - cone.F * cone.H;
    double t2 = (cone.A - lambda[col]) * cone.F - cone.G * cone.H;
    if (std::abs(t2) <= 1e-12 || std::abs(cone.G) <= 1e-12) {
      return std::nullopt;
    }
    double ratio = t1 / t2;
    double t3 = -(cone.A - lambda[col]) * ratio / cone.G - cone.H / cone.G;
    double mi = 1.0 / std::sqrt(1.0 + ratio * ratio + t3 * t3);
    double li = ratio * mi;
    double ni = t3 * mi;
    if (!finite(li) || !finite(mi) || !finite(ni)) {
      return std::nullopt;
    }
    T1(0, col) = li;
    T1(1, col) = mi;
    T1(2, col) = ni;
  }
  cv::Vec3d li(T1(0, 0), T1(0, 1), T1(0, 2));
  cv::Vec3d mi(T1(1, 0), T1(1, 1), T1(1, 2));
  cv::Vec3d ni(T1(2, 0), T1(2, 1), T1(2, 2));
  if (li.cross(mi).dot(ni) < 0.0) {
    T1 = T1 * -1.0;
  }

  cv::Vec3d T2;
  for (int col = 0; col < 3; ++col) {
    if (std::abs(lambda[col]) <= 1e-12) {
      return std::nullopt;
    }
    T2[col] = -(cone.U * T1(0, col) + cone.V * T1(1, col) + cone.W * T1(2, col)) / lambda[col];
  }
  if (!finiteVec3(T2)) {
    return std::nullopt;
  }

  std::array<Circle3d, 2> circles;
  double lValues[2] = {l, -l};
  for (int i = 0; i < 2; ++i) {
    double lValue = lValues[i];
    cv::Vec3d gaze = multiply(T1, cv::Vec3d(lValue, m, n));

    cv::Matx33d T3;
    if (std::abs(lValue) <= 1e-12) {
      if (std::abs(n - 1.0) > 1e-9) {
        return std::nullopt;
      }
      T3 = cv::Matx33d(
          0.0, -1.0, 0.0,
          1.0, 0.0, 0.0,
          0.0, 0.0, 1.0);
    } else {
      int lSign = sign(lValue);
      T3 = cv::Matx33d(
          0.0, -n * lSign, lValue,
          static_cast<double>(lSign), 0.0, 0.0,
          0.0, std::abs(lValue), n);
    }

    double A = lambdaColumnDot(lambda, T3, 0, 0);
    double B = lambdaColumnDot(lambda, T3, 0, 2);
    double C = lambdaColumnDot(lambda, T3, 1, 2);
    double D = lambdaColumnDot(lambda, T3, 2, 2);
    double denominatorSquared = B * B + C * C - A * D;
    if (!finite(A) || !finite(B) || !finite(C) || !finite(D) ||
        !finite(denominatorSquared) || denominatorSquared <= 0.0 ||
        std::abs(A) <= 1e-12) {
      return std::nullopt;
    }

    double denominator = std::sqrt(denominatorSquared);
    cv::Vec3d centerInXPrime;
    centerInXPrime[2] = A * circleRadius / denominator;
    centerInXPrime[0] = -B / A * centerInXPrime[2];
    centerInXPrime[1] = -C / A * centerInXPrime[2];
    if (!finiteVec3(centerInXPrime)) {
      return std::nullopt;
    }

    cv::Vec3d center = cv::Vec3d(0.0, 0.0, focalLength) + multiply(T1, T2 + multiply(T3, centerInXPrime));
    if (center[2] < 0.0) {
      centerInXPrime = -centerInXPrime;
      center = cv::Vec3d(0.0, 0.0, focalLength) + multiply(T1, T2 + multiply(T3, centerInXPrime));
    }
    if (!finiteVec3(center) || !finiteVec3(gaze)) {
      return std::nullopt;
    }

    if (gaze.dot(center) > 0.0) {
      gaze = -gaze;
    }

    Circle3d &circle = circles[i];
    circle.center = center;
    circle.normal = normalize3(gaze);
    circle.radius = circleRadius;
  }

  for (const Circle3d &circle : circles) {
    if (!finiteVec3(circle.center) || !finiteVec3(circle.normal) || circle.radius <= 0.0) {
      return std::nullopt;
    }
  }
  return circles;
}

std::optional<EllipseInternal> projectCircle(const Circle3d &circle, double focalLength) {
  const cv::Vec3d &c = circle.center;
  const cv::Vec3d &n = circle.normal;
  double r = circle.radius;
  double f = focalLength;
  double cn = c.dot(n);
  double c2r2 = c.dot(c) - r * r;
  cv::Vec3d abc(
      cn * cn - 2.0 * cn * c[0] * n[0] + c2r2 * n[0] * n[0],
      cn * cn - 2.0 * cn * c[1] * n[1] + c2r2 * n[1] * n[1],
      cn * cn - 2.0 * cn * c[2] * n[2] + c2r2 * n[2] * n[2]);
  double F = 2.0 * (c2r2 * n[1] * n[2] - cn * (n[1] * c[2] + n[2] * c[1]));
  double G = 2.0 * (c2r2 * n[2] * n[0] - cn * (n[2] * c[0] + n[0] * c[2]));
  double H = 2.0 * (c2r2 * n[0] * n[1] - cn * (n[0] * c[1] + n[1] * c[0]));
  Conic conic{abc[0], H, abc[1], G * f, F * f, abc[2] * f * f};
  double disc = conic.B * conic.B - 4.0 * conic.A * conic.C;
  if (disc >= 0.0 || std::abs(disc) <= 1e-12) {
    return std::nullopt;
  }
  double centerX = (2.0 * conic.C * conic.D - conic.B * conic.E) / disc;
  double centerY = (2.0 * conic.A * conic.E - conic.B * conic.D) / disc;
  double rootTerm = std::sqrt((conic.A - conic.C) * (conic.A - conic.C) + conic.B * conic.B);
  double temp = 2.0 * (conic.A * conic.E * conic.E + conic.C * conic.D * conic.D -
                       conic.B * conic.D * conic.E + disc * conic.F);
  double minor = -std::sqrt(std::abs(temp * (conic.A + conic.C - rootTerm))) / disc;
  double major = -std::sqrt(std::abs(temp * (conic.A + conic.C + rootTerm))) / disc;
  double angle = 0.0;
  if (std::abs(conic.B) <= 1e-12 && conic.A < conic.C) {
    angle = 0.0;
  } else if (std::abs(conic.B) <= 1e-12) {
    angle = 0.5 * CV_PI;
  } else {
    angle = std::atan((conic.C - conic.A - rootTerm) / conic.B);
  }
  if (!std::isfinite(centerX) || !std::isfinite(centerY) || !std::isfinite(minor) || !std::isfinite(major) ||
      minor < 0.0 || major < 0.0) {
    return std::nullopt;
  }
  if (minor > major) {
    std::swap(minor, major);
    angle += 0.5 * CV_PI;
  }
  return EllipseInternal{cv::Point2d(centerX, centerY), minor, major, angle};
}

std::optional<EllipseInternal> projectSphere(const cv::Vec3d &center, double radius, double focalLength) {
  if (!finiteVec3(center) || !finite(radius) || radius <= 0.0 ||
      !finite(focalLength) || focalLength <= 0.0 || std::abs(center[2]) <= 1e-12) {
    return std::nullopt;
  }
  double scale = focalLength / center[2];
  double projectedRadius = scale * radius;
  if (!finite(projectedRadius) || projectedRadius <= 0.0) {
    return std::nullopt;
  }
  return EllipseInternal{
      cv::Point2d(scale * center[0], scale * center[1]),
      projectedRadius,
      projectedRadius,
      0.0};
}

double ellipseCircumference(const EllipseInternal &ellipse) {
  double a = ellipse.minorRadius;
  double b = ellipse.majorRadius;
  if (!finite(a) || !finite(b) || a <= 0.0 || b <= 0.0) {
    return std::numeric_limits<double>::quiet_NaN();
  }
  return CV_PI * (3.0 * (a + b) - std::sqrt((3.0 * a + b) * (a + 3.0 * b)));
}

struct EdgeSearchData {
  std::vector<cv::Point2d> edges;
};

EdgeSearchData getEdges(const cv::Mat &frame,
                        const cv::Vec3d &predictedGazeVector,
                        double predictedPupilRadius,
                        const cv::Vec3d &sphereCenter,
                        double sphereRadius,
                        double focalLength,
                        const Pye3dCamera &camera,
                        double majorAxisFactor = 2.5) {
  EdgeSearchData data;
  if (frame.empty() || frame.channels() != 1 || !finiteVec3(predictedGazeVector) ||
      !finiteVec3(sphereCenter) || !finite(predictedPupilRadius) ||
      !finite(sphereRadius) || sphereRadius <= 0.0 ||
      !finite(focalLength) || focalLength <= 0.0) {
    return data;
  }

  cv::Vec3d predictedPupilCenter = sphereCenter + predictedGazeVector * sphereRadius;
  double predictedDepth = norm3(predictedPupilCenter);
  if (!finite(predictedDepth) || predictedDepth <= 1e-12) {
    return data;
  }
  cv::Point2d projectedPupilCenter = projectPoint(predictedPupilCenter, focalLength);
  double majorAxisEstimate = predictedPupilRadius / predictedDepth * focalLength;
  if (!finitePoint2(projectedPupilCenter) || !finite(majorAxisEstimate)) {
    return data;
  }

  double x = projectedPupilCenter.x + camera.width * 0.5;
  double y = projectedPupilCenter.y + camera.height * 0.5;
  double majorAxis = majorAxisFactor * majorAxisEstimate;
  int ymin = std::max(0, static_cast<int>(y - majorAxis));
  int ymax = std::min(frame.rows, static_cast<int>(y + majorAxis));
  int xmin = std::max(0, static_cast<int>(x - majorAxis));
  int xmax = std::min(frame.cols, static_cast<int>(x + majorAxis));
  if (ymin >= ymax || xmin >= xmax) {
    return data;
  }

  cv::Mat frameRoi = frame(cv::Rect(xmin, ymin, xmax - xmin, ymax - ymin));
  cv::Mat opened;
  cv::Mat kernel = cv::getStructuringElement(cv::MORPH_ELLIPSE, cv::Size(9, 9));
  cv::morphologyEx(frameRoi, opened, cv::MORPH_OPEN, kernel);
  cv::Mat blurred;
  cv::medianBlur(opened, blurred, 5);
  cv::Mat normalized;
  cv::normalize(blurred, normalized, 0.0, 255.0, cv::NORM_MINMAX);
  cv::Mat edgeFrame;
  cv::Canny(normalized, edgeFrame, 100.0, 100.0, 5);

  std::vector<cv::Point> nonZero;
  cv::findNonZero(edgeFrame, nonZero);
  data.edges.reserve(nonZero.size());
  for (const cv::Point &edge : nonZero) {
    data.edges.emplace_back(static_cast<double>(edge.x + xmin), static_cast<double>(edge.y + ymin));
  }
  return data;
}

std::vector<cv::Vec3d> unprojectEdgesToSphere(const std::vector<cv::Point2d> &edges,
                                              double focalLength,
                                              const cv::Vec3d &sphereCenter,
                                              double sphereRadius,
                                              int width,
                                              int height) {
  std::vector<cv::Vec3d> points;
  points.reserve(edges.size());
  for (const cv::Point2d &edge : edges) {
    cv::Vec3d direction(edge.x - width * 0.5, edge.y - height * 0.5, focalLength);
    direction = normalize3(direction);
    cv::Vec3d origin(0.0, 0.0, 0.0);
    double intermediate = direction.dot(origin - sphereCenter);
    double discriminant =
        intermediate * intermediate - (origin - sphereCenter).dot(origin - sphereCenter) + sphereRadius * sphereRadius;
    if (finite(discriminant) && discriminant > 0.0) {
      double sqr = std::sqrt(discriminant);
      double d1 = -intermediate + sqr;
      double d2 = -intermediate - sqr;
      double d = std::min(d1, d2);
      cv::Vec3d point = origin + direction * d;
      if (finiteVec3(point)) {
        points.push_back(point);
      }
    }
  }
  return points;
}

struct SphereSearchResult {
  cv::Vec3d gazeVector = cv::Vec3d(0.0, 0.0, -1.0);
  double pupilRadius = 0.0;
  std::vector<cv::Vec3d> inliers;
};

SphereSearchResult findBestCircle(const std::vector<cv::Vec3d> &edgesOnSphere,
                                  const cv::Vec3d &initialPupilNormal,
                                  double initialPupilRadius,
                                  const cv::Vec3d &sphereCenter,
                                  double sphereRadius,
                                  double positionVariance,
                                  double stepSize,
                                  double bandwidthPixels,
                                  double focalLength) {
  SphereSearchResult result;
  if (edgesOnSphere.empty() || !finiteVec3(initialPupilNormal) ||
      !finite(initialPupilRadius) || initialPupilRadius <= 0.0 ||
      !finiteVec3(sphereCenter) || !finite(sphereRadius) || sphereRadius <= 0.0 ||
      !finite(positionVariance) || !finite(stepSize) || stepSize <= 0.0 ||
      !finite(bandwidthPixels) || !finite(focalLength) || focalLength <= 0.0 ||
      initialPupilRadius >= sphereRadius) {
    return result;
  }

  double h = sphereRadius - std::sqrt(sphereRadius * sphereRadius - initialPupilRadius * initialPupilRadius);
  double pupilChord = std::sqrt(2.0 * sphereRadius * h);
  double pupilAlpha = 2.0 * std::asin((pupilChord * 0.5) / sphereRadius);
  double extendedChord = 2.0 * sphereRadius * std::sin((positionVariance + pupilAlpha) * 0.5);
  cv::Vec3d initialPupilCenter = sphereCenter + initialPupilNormal * sphereRadius;

  std::vector<cv::Vec3d> filteredEdges;
  filteredEdges.reserve(edgesOnSphere.size());
  for (const cv::Vec3d &edge : edgesOnSphere) {
    if (norm3(edge - initialPupilCenter) < extendedChord) {
      filteredEdges.push_back(edge);
    }
  }

  double phiInitial = std::atan2(initialPupilNormal[2], initialPupilNormal[0]);
  double thetaInitial = std::acos(initialPupilNormal[1]);
  int edgeCountMax = 0;
  double bestPhi = 0.0;
  double bestTheta = 0.0;
  for (double phi = phiInitial - positionVariance; phi < phiInitial + positionVariance; phi += stepSize) {
    for (double theta = thetaInitial - positionVariance; theta < thetaInitial + positionVariance; theta += stepSize) {
      cv::Vec3d currentGazeVector = sph2cart(phi, theta);
      cv::Vec3d currentPupilCenter = sphereCenter + currentGazeVector * sphereRadius;
      double bandwidthMm = bandwidthPixels * currentPupilCenter[2] / focalLength;
      int edgeCount = 0;
      double lower = (initialPupilRadius - bandwidthMm) * (initialPupilRadius - bandwidthMm);
      double upper = (initialPupilRadius + bandwidthMm) * (initialPupilRadius + bandwidthMm);
      for (const cv::Vec3d &edge : filteredEdges) {
        double distanceSquared = (edge - currentPupilCenter).dot(edge - currentPupilCenter);
        if (lower < distanceSquared && distanceSquared < upper) {
          ++edgeCount;
        }
      }
      if (edgeCount > edgeCountMax) {
        edgeCountMax = edgeCount;
        bestPhi = phi;
        bestTheta = theta;
      }
    }
  }

  if (edgeCountMax <= 0) {
    return result;
  }

  result.gazeVector = sph2cart(bestPhi, bestTheta);
  cv::Vec3d pupilCenter = sphereCenter + result.gazeVector * sphereRadius;
  double bandwidthMm = bandwidthPixels * pupilCenter[2] / focalLength;
  double lower = (initialPupilRadius - bandwidthMm) * (initialPupilRadius - bandwidthMm);
  double upper = (initialPupilRadius + bandwidthMm) * (initialPupilRadius + bandwidthMm);
  double pupilRadiusAccum = 0.0;
  for (const cv::Vec3d &edge : filteredEdges) {
    double distanceSquared = (edge - pupilCenter).dot(edge - pupilCenter);
    if (lower < distanceSquared && distanceSquared < upper) {
      result.inliers.push_back(edge);
      pupilRadiusAccum += std::sqrt(distanceSquared);
    }
  }
  if (!result.inliers.empty()) {
    result.pupilRadius = pupilRadiusAccum / static_cast<double>(result.inliers.size());
  }
  return result;
}

SphereSearchResult searchOnSphere(const std::vector<cv::Vec3d> &edgesOnSphere,
                                  const cv::Vec3d &predictedGazeVector,
                                  double predictedPupilRadius,
                                  const cv::Vec3d &sphereCenter,
                                  double sphereRadius,
                                  double focalLength) {
  SphereSearchResult first = findBestCircle(
      edgesOnSphere,
      predictedGazeVector,
      predictedPupilRadius,
      sphereCenter,
      sphereRadius,
      0.2,
      0.05,
      6.0,
      focalLength);
  return findBestCircle(
      edgesOnSphere,
      first.gazeVector,
      first.pupilRadius,
      sphereCenter,
      sphereRadius,
      0.05,
      0.01,
      2.0,
      focalLength);
}

struct MsgpackValue {
  enum class Type { Number, String, Array, Map };
  Type type = Type::Number;
  double number = 0.0;
  std::string string;
  std::vector<MsgpackValue> array;
  std::map<std::string, MsgpackValue> map;
};

class MsgpackReader {
public:
  explicit MsgpackReader(std::vector<unsigned char> bytes) : bytes_(std::move(bytes)) {}

  std::optional<MsgpackValue> parse() {
    pos_ = 0;
    MsgpackValue value;
    if (!parseValue(&value) || pos_ != bytes_.size()) {
      return std::nullopt;
    }
    return value;
  }

private:
  bool readByte(unsigned char *out) {
    if (pos_ >= bytes_.size()) {
      return false;
    }
    *out = bytes_[pos_++];
    return true;
  }

  bool readUnsigned(int count, std::uint64_t *out) {
    if (pos_ + static_cast<std::size_t>(count) > bytes_.size()) {
      return false;
    }
    std::uint64_t value = 0;
    for (int i = 0; i < count; ++i) {
      value = (value << 8) | bytes_[pos_++];
    }
    *out = value;
    return true;
  }

  bool readString(std::size_t size, std::string *out) {
    if (pos_ + size > bytes_.size()) {
      return false;
    }
    out->assign(reinterpret_cast<const char *>(bytes_.data() + pos_), size);
    pos_ += size;
    return true;
  }

  bool parseArray(std::size_t size, MsgpackValue *out) {
    out->type = MsgpackValue::Type::Array;
    out->array.clear();
    out->array.reserve(size);
    for (std::size_t i = 0; i < size; ++i) {
      MsgpackValue child;
      if (!parseValue(&child)) {
        return false;
      }
      out->array.push_back(std::move(child));
    }
    return true;
  }

  bool parseMap(std::size_t size, MsgpackValue *out) {
    out->type = MsgpackValue::Type::Map;
    out->map.clear();
    for (std::size_t i = 0; i < size; ++i) {
      MsgpackValue key;
      MsgpackValue value;
      if (!parseValue(&key) || key.type != MsgpackValue::Type::String || !parseValue(&value)) {
        return false;
      }
      out->map.emplace(std::move(key.string), std::move(value));
    }
    return true;
  }

  bool parseValue(MsgpackValue *out) {
    unsigned char tag = 0;
    if (!readByte(&tag)) {
      return false;
    }
    if (tag <= 0x7f) {
      out->type = MsgpackValue::Type::Number;
      out->number = static_cast<double>(tag);
      return true;
    }
    if ((tag & 0xf0) == 0x80) {
      return parseMap(tag & 0x0f, out);
    }
    if ((tag & 0xf0) == 0x90) {
      return parseArray(tag & 0x0f, out);
    }
    if ((tag & 0xe0) == 0xa0) {
      out->type = MsgpackValue::Type::String;
      return readString(tag & 0x1f, &out->string);
    }

    std::uint64_t raw = 0;
    switch (tag) {
    case 0xc0:
      out->type = MsgpackValue::Type::Number;
      out->number = 0.0;
      return true;
    case 0xc2:
      out->type = MsgpackValue::Type::Number;
      out->number = 0.0;
      return true;
    case 0xc3:
      out->type = MsgpackValue::Type::Number;
      out->number = 1.0;
      return true;
    case 0xcc:
      if (!readUnsigned(1, &raw)) return false;
      out->type = MsgpackValue::Type::Number;
      out->number = static_cast<double>(raw);
      return true;
    case 0xcd:
      if (!readUnsigned(2, &raw)) return false;
      out->type = MsgpackValue::Type::Number;
      out->number = static_cast<double>(raw);
      return true;
    case 0xce:
      if (!readUnsigned(4, &raw)) return false;
      out->type = MsgpackValue::Type::Number;
      out->number = static_cast<double>(raw);
      return true;
    case 0xcf:
      if (!readUnsigned(8, &raw)) return false;
      out->type = MsgpackValue::Type::Number;
      out->number = static_cast<double>(raw);
      return true;
    case 0xd0:
      if (!readUnsigned(1, &raw)) return false;
      out->type = MsgpackValue::Type::Number;
      out->number = static_cast<double>(signedFromUnsigned(raw, 8));
      return true;
    case 0xd1:
      if (!readUnsigned(2, &raw)) return false;
      out->type = MsgpackValue::Type::Number;
      out->number = static_cast<double>(signedFromUnsigned(raw, 16));
      return true;
    case 0xd2:
      if (!readUnsigned(4, &raw)) return false;
      out->type = MsgpackValue::Type::Number;
      out->number = static_cast<double>(signedFromUnsigned(raw, 32));
      return true;
    case 0xd3:
      if (!readUnsigned(8, &raw)) return false;
      out->type = MsgpackValue::Type::Number;
      out->number = static_cast<double>(signedFromUnsigned(raw, 64));
      return true;
    case 0xca: {
      if (!readUnsigned(4, &raw)) return false;
      std::uint32_t bits = static_cast<std::uint32_t>(raw);
      float value = 0.0f;
      std::memcpy(&value, &bits, sizeof(value));
      out->type = MsgpackValue::Type::Number;
      out->number = static_cast<double>(value);
      return true;
    }
    case 0xcb: {
      if (!readUnsigned(8, &raw)) return false;
      double value = 0.0;
      std::memcpy(&value, &raw, sizeof(value));
      out->type = MsgpackValue::Type::Number;
      out->number = value;
      return true;
    }
    case 0xd9:
      if (!readUnsigned(1, &raw)) return false;
      out->type = MsgpackValue::Type::String;
      return readString(static_cast<std::size_t>(raw), &out->string);
    case 0xda:
      if (!readUnsigned(2, &raw)) return false;
      out->type = MsgpackValue::Type::String;
      return readString(static_cast<std::size_t>(raw), &out->string);
    case 0xdb:
      if (!readUnsigned(4, &raw)) return false;
      out->type = MsgpackValue::Type::String;
      return readString(static_cast<std::size_t>(raw), &out->string);
    case 0xdc:
      if (!readUnsigned(2, &raw)) return false;
      return parseArray(static_cast<std::size_t>(raw), out);
    case 0xdd:
      if (!readUnsigned(4, &raw)) return false;
      return parseArray(static_cast<std::size_t>(raw), out);
    case 0xde:
      if (!readUnsigned(2, &raw)) return false;
      return parseMap(static_cast<std::size_t>(raw), out);
    case 0xdf:
      if (!readUnsigned(4, &raw)) return false;
      return parseMap(static_cast<std::size_t>(raw), out);
    default:
      if (tag >= 0xe0) {
        out->type = MsgpackValue::Type::Number;
        out->number = static_cast<double>(signedFromUnsigned(tag, 8));
        return true;
      }
      return false;
    }
  }

  std::vector<unsigned char> bytes_;
  std::size_t pos_ = 0;
};

const MsgpackValue *mapGet(const MsgpackValue &value, const std::string &key) {
  if (value.type != MsgpackValue::Type::Map) {
    return nullptr;
  }
  auto it = value.map.find(key);
  return it == value.map.end() ? nullptr : &it->second;
}

bool toMatrix(const MsgpackValue &value, std::vector<std::vector<double>> *out) {
  if (value.type != MsgpackValue::Type::Array) {
    return false;
  }
  out->clear();
  out->reserve(value.array.size());
  for (const MsgpackValue &row : value.array) {
    if (row.type != MsgpackValue::Type::Array) {
      return false;
    }
    std::vector<double> values;
    values.reserve(row.array.size());
    for (const MsgpackValue &cell : row.array) {
      if (cell.type != MsgpackValue::Type::Number) {
        return false;
      }
      values.push_back(cell.number);
    }
    out->push_back(std::move(values));
  }
  return true;
}

bool toVectorFromMatrix(const MsgpackValue &value, std::vector<double> *out) {
  std::vector<std::vector<double>> matrix;
  if (!toMatrix(value, &matrix)) {
    return false;
  }
  out->clear();
  for (const auto &row : matrix) {
    for (double cell : row) {
      out->push_back(cell);
    }
  }
  return true;
}

struct RefractionPipeline {
  std::vector<std::vector<int>> powersByFeature;
  std::vector<double> mean;
  std::vector<double> variance;
  std::vector<std::vector<double>> coefficientsByOutput;
  std::vector<double> intercept;

  bool valid() const {
    return !powersByFeature.empty() &&
           powersByFeature.size() == mean.size() &&
           powersByFeature.size() == variance.size() &&
           !coefficientsByOutput.empty() &&
           intercept.size() == coefficientsByOutput.size();
  }

  std::vector<double> apply(const std::vector<double> &x) const {
    if (!valid()) {
      return {};
    }
    std::vector<double> features(powersByFeature.size(), 1.0);
    for (std::size_t feature = 0; feature < powersByFeature.size(); ++feature) {
      double value = 1.0;
      for (std::size_t input = 0; input < powersByFeature[feature].size() && input < x.size(); ++input) {
        for (int power = 0; power < powersByFeature[feature][input]; ++power) {
          value *= x[input];
        }
      }
      features[feature] = (value - mean[feature]) / std::sqrt(variance[feature]);
    }

    std::vector<double> output(coefficientsByOutput.size(), 0.0);
    for (std::size_t outIdx = 0; outIdx < coefficientsByOutput.size(); ++outIdx) {
      double value = intercept[outIdx];
      const std::vector<double> &coefs = coefficientsByOutput[outIdx];
      for (std::size_t feature = 0; feature < features.size() && feature < coefs.size(); ++feature) {
        value += coefs[feature] * features[feature];
      }
      output[outIdx] = value;
    }
    return output;
  }
};

std::optional<RefractionPipeline> loadRefractionPipeline(const std::filesystem::path &path) {
  std::ifstream input(path, std::ios::binary);
  if (!input.is_open()) {
    return std::nullopt;
  }
  std::vector<unsigned char> bytes((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
  auto root = MsgpackReader(std::move(bytes)).parse();
  if (!root) {
    return std::nullopt;
  }
  const MsgpackValue *version = mapGet(*root, "version");
  const MsgpackValue *steps = mapGet(*root, "steps");
  if (!version || version->type != MsgpackValue::Type::Number ||
      static_cast<int>(version->number) != 1 || !steps) {
    return std::nullopt;
  }

  const MsgpackValue *poly = mapGet(*steps, "PolynomialFeatures");
  const MsgpackValue *scaler = mapGet(*steps, "StandardScaler");
  const MsgpackValue *linear = mapGet(*steps, "LinearRegression");
  if (!poly || !scaler || !linear) {
    return std::nullopt;
  }
  const MsgpackValue *powersValue = mapGet(*poly, "powers");
  const MsgpackValue *meanValue = mapGet(*scaler, "mean");
  const MsgpackValue *varValue = mapGet(*scaler, "var");
  const MsgpackValue *coefValue = mapGet(*linear, "coef");
  const MsgpackValue *interceptValue = mapGet(*linear, "intercept");
  if (!powersValue || !meanValue || !varValue || !coefValue || !interceptValue) {
    return std::nullopt;
  }

  std::vector<std::vector<double>> powersInputByFeature;
  std::vector<std::vector<double>> coefFeatureByOutput;
  RefractionPipeline pipeline;
  if (!toMatrix(*powersValue, &powersInputByFeature) ||
      !toVectorFromMatrix(*meanValue, &pipeline.mean) ||
      !toVectorFromMatrix(*varValue, &pipeline.variance) ||
      !toMatrix(*coefValue, &coefFeatureByOutput) ||
      !toVectorFromMatrix(*interceptValue, &pipeline.intercept)) {
    return std::nullopt;
  }

  if (powersInputByFeature.empty()) {
    return std::nullopt;
  }
  std::size_t featureCount = powersInputByFeature.front().size();
  pipeline.powersByFeature.assign(featureCount, std::vector<int>(powersInputByFeature.size(), 0));
  for (std::size_t inputIdx = 0; inputIdx < powersInputByFeature.size(); ++inputIdx) {
    if (powersInputByFeature[inputIdx].size() != featureCount) {
      return std::nullopt;
    }
    for (std::size_t featureIdx = 0; featureIdx < featureCount; ++featureIdx) {
      pipeline.powersByFeature[featureIdx][inputIdx] = static_cast<int>(powersInputByFeature[inputIdx][featureIdx]);
    }
  }

  if (coefFeatureByOutput.empty()) {
    return std::nullopt;
  }
  std::size_t outputCount = coefFeatureByOutput.front().size();
  pipeline.coefficientsByOutput.assign(outputCount, std::vector<double>(coefFeatureByOutput.size(), 0.0));
  for (std::size_t featureIdx = 0; featureIdx < coefFeatureByOutput.size(); ++featureIdx) {
    if (coefFeatureByOutput[featureIdx].size() != outputCount) {
      return std::nullopt;
    }
    for (std::size_t outputIdx = 0; outputIdx < outputCount; ++outputIdx) {
      pipeline.coefficientsByOutput[outputIdx][featureIdx] = coefFeatureByOutput[featureIdx][outputIdx];
    }
  }

  if (!pipeline.valid()) {
    return std::nullopt;
  }
  return pipeline;
}

std::filesystem::path resolveRefractionModelDir(const std::string &modelDir) {
  std::filesystem::path configured(modelDir);
  const std::filesystem::path referenceFallback =
      "ref/portable_rawk4_gaze_package/src/pye3d/refraction_models";
  const std::filesystem::path cwd = std::filesystem::current_path();
  const std::filesystem::path cwdParent = cwd.parent_path();
  const std::vector<std::filesystem::path> candidates = {
      configured,
      cwd / configured,
      cwdParent / configured,
      cwd / referenceFallback,
      cwdParent / referenceFallback,
  };
  for (const std::filesystem::path &candidate : candidates) {
    if (std::filesystem::exists(candidate)) {
      return candidate;
    }
  }
  return configured;
}

class Refractionizer {
public:
  explicit Refractionizer(const std::string &modelDir) {
    load(modelDir);
  }

  bool valid() const {
    return sphereCenter_.valid() && pupilCircle_.valid();
  }

  cv::Vec3d correctSphereCenter(const cv::Vec3d &sphereCenter) const {
    if (!sphereCenter_.valid()) {
      return sphereCenter;
    }
    std::vector<double> out = sphereCenter_.apply({sphereCenter[0], sphereCenter[1], sphereCenter[2]});
    if (out.size() < 3 || !finite(out[0]) || !finite(out[1]) || !finite(out[2])) {
      return sphereCenter;
    }
    return cv::Vec3d(out[0], out[1], out[2]);
  }

  Circle3d correctPupilCircle(const cv::Vec3d &sphereCenter,
                              const cv::Vec3d &correctedSphereCenter,
                              const Circle3d &circle,
                              double eyeRadius) const {
    if (!pupilCircle_.valid()) {
      return circle;
    }
    std::vector<double> out = pupilCircle_.apply({
        sphereCenter[0],
        sphereCenter[1],
        sphereCenter[2],
        circle.normal[0],
        circle.normal[1],
        circle.normal[2],
        circle.radius});
    if (out.size() < 4 || !finite(out[0]) || !finite(out[1]) || !finite(out[2]) || !finite(out[3])) {
      return circle;
    }
    cv::Vec3d correctedNormal = normalize3(cv::Vec3d(out[0], out[1], out[2]));
    Circle3d corrected;
    corrected.normal = correctedNormal;
    corrected.radius = out[3];
    corrected.center = correctedSphereCenter + correctedNormal * eyeRadius;
    return corrected;
  }

private:
  void load(const std::string &modelDir) {
    std::filesystem::path dir = resolveRefractionModelDir(modelDir);
    sphereCenter_ = loadRefractionPipeline(dir / "default_refraction_model_sphere_center_degree_3.msgpack").value_or(RefractionPipeline{});
    pupilCircle_ = loadRefractionPipeline(dir / "default_refraction_model_pupil_circle_degree_3.msgpack").value_or(RefractionPipeline{});
  }

  RefractionPipeline sphereCenter_;
  RefractionPipeline pupilCircle_;
};

struct Line2d {
  cv::Point2d origin = cv::Point2d(0.0, 0.0);
  cv::Point2d direction = cv::Point2d(0.0, 0.0);
};

struct Observation {
  bool valid = false;
  std::uint64_t storageId = 0;
  EllipseInternal ellipse;
  double confidence2d = 0.0;
  double confidence = 0.0;
  double timestamp = 0.0;
  std::array<Circle3d, 2> circlePair{};
  Line2d gaze2d;
  std::array<cv::Matx<double, 2, 3>, 1> aux2d{};
  std::array<cv::Matx<double, 3, 4>, 2> aux3d{};
};

bool finiteLine2d(const Line2d &line) {
  return finitePoint2(line.origin) && finitePoint2(line.direction);
}

cv::Vec3d multiply33(const cv::Matx33d &matrix, const cv::Vec3d &vector) {
  return cv::Vec3d(
      matrix(0, 0) * vector[0] + matrix(0, 1) * vector[1] + matrix(0, 2) * vector[2],
      matrix(1, 0) * vector[0] + matrix(1, 1) * vector[1] + matrix(1, 2) * vector[2],
      matrix(2, 0) * vector[0] + matrix(2, 1) * vector[1] + matrix(2, 2) * vector[2]);
}

bool storableObservation(const Observation &obs, double confidenceThreshold) {
  return obs.valid && finite(obs.confidence) && finite(obs.timestamp) &&
         finite(confidenceThreshold) && obs.confidence >= confidenceThreshold;
}

bool observationTimeLess(const Observation &lhs, const Observation &rhs) {
  if (lhs.timestamp != rhs.timestamp) {
    return lhs.timestamp < rhs.timestamp;
  }
  return lhs.storageId < rhs.storageId;
}

class RecentObservationStorage {
public:
  explicit RecentObservationStorage(double confidenceThreshold, int maxCount)
      : confidenceThreshold_(confidenceThreshold), maxCount_(std::max(1, maxCount)) {}

  void add(const Observation &obs) {
    if (!storableObservation(obs, confidenceThreshold_)) {
      return;
    }
    values_.push_back(obs);
    while (values_.size() > static_cast<std::size_t>(maxCount_)) {
      values_.pop_front();
    }
  }

  void clear() { values_.clear(); }
  int count() const { return static_cast<int>(values_.size()); }
  std::vector<Observation> observations() const {
    return std::vector<Observation>(values_.begin(), values_.end());
  }

private:
  double confidenceThreshold_ = 0.0;
  int maxCount_ = 1;
  std::deque<Observation> values_;
};

class BinnedObservationStorage {
public:
  BinnedObservationStorage(Pye3dCamera camera,
                           double confidenceThreshold,
                           int horizontalBins,
                           int perBinLimit,
                           int forgetObservationCount,
                           double forgetSeconds)
      : camera_(camera),
        confidenceThreshold_(confidenceThreshold),
        perBinLimit_(std::max(1, perBinLimit)),
        forgetObservationCount_(std::max(1, forgetObservationCount)),
        forgetSeconds_(finite(forgetSeconds) ? std::max(0.0, forgetSeconds) : 0.0) {
    camera_.width = std::max(1, camera_.width);
    camera_.height = std::max(1, camera_.height);
    horizontalBins_ = std::clamp(horizontalBins, 1, camera_.width);
    pixelsPerBin_ = camera_.width / static_cast<double>(horizontalBins_);
    if (!finite(pixelsPerBin_) || pixelsPerBin_ <= 0.0) {
      pixelsPerBin_ = 1.0;
    }
    verticalBins_ =
        std::clamp(static_cast<int>(std::round(camera_.height / pixelsPerBin_)), 1, camera_.height);
    totalBins_ = static_cast<std::int64_t>(horizontalBins_) * static_cast<std::int64_t>(verticalBins_);
  }

  void add(const Observation &obs) {
    if (!storableObservation(obs, confidenceThreshold_)) {
      return;
    }
    std::int64_t idx = binIndex(obs);
    if (idx < 0 || idx >= totalBins_) {
      return;
    }
    Observation stored = obs;
    stored.storageId = nextId_++;
    auto &bin = byBin_[idx];
    auto binIt = std::upper_bound(bin.begin(), bin.end(), stored, observationTimeLess);
    bin.insert(binIt, stored);
    auto timeIt = std::upper_bound(byTime_.begin(), byTime_.end(), stored, observationTimeLess);
    byTime_.insert(timeIt, stored);
    trimBin(idx);
    trimByAge(stored.timestamp);
  }

  void clear() {
    byBin_.clear();
    byTime_.clear();
    nextId_ = 1;
  }

  int count() const { return static_cast<int>(byTime_.size()); }
  std::vector<Observation> observations() const { return byTime_; }
  std::int64_t binIndexForTest(const Observation &obs) const { return binIndex(obs); }

private:
  std::int64_t binIndex(const Observation &obs) const {
    if (!finite(obs.ellipse.center.x) || !finite(obs.ellipse.center.y) ||
        !finite(pixelsPerBin_) || pixelsPerBin_ <= 0.0) {
      return -1;
    }
    double xBin = std::floor((obs.ellipse.center.x + camera_.width * 0.5) / pixelsPerBin_);
    double yBin = std::floor((obs.ellipse.center.y + camera_.height * 0.5) / pixelsPerBin_);
    if (!finite(xBin) || !finite(yBin)) {
      return -1;
    }
    std::int64_t x = static_cast<std::int64_t>(xBin);
    std::int64_t y = static_cast<std::int64_t>(yBin);
    return x + y * static_cast<std::int64_t>(verticalBins_);
  }

  void trimBin(std::int64_t idx) {
    auto &bin = byBin_[idx];
    while (bin.size() > static_cast<std::size_t>(perBinLimit_)) {
      const Observation old = bin.front();
      bin.pop_front();
      auto it = std::find_if(byTime_.begin(), byTime_.end(), [&](const Observation &value) {
        return value.storageId == old.storageId;
      });
      if (it != byTime_.end()) {
        byTime_.erase(it);
      }
    }
  }

  void trimByAge(double currentTimestamp) {
    if (!finite(currentTimestamp)) {
      return;
    }
    while (byTime_.size() > static_cast<std::size_t>(forgetObservationCount_)) {
      const double oldestAge = currentTimestamp - byTime_.front().timestamp;
      if (!finite(oldestAge) || oldestAge < forgetSeconds_) {
        break;
      }
      Observation old = byTime_.front();
      byTime_.erase(byTime_.begin());
      std::int64_t idx = binIndex(old);
      auto binIt = byBin_.find(idx);
      if (binIt != byBin_.end()) {
        auto &bin = binIt->second;
        auto valueIt = std::find_if(bin.begin(), bin.end(), [&](const Observation &value) {
          return value.storageId == old.storageId;
        });
        if (valueIt != bin.end()) {
          bin.erase(valueIt);
        }
        if (bin.empty()) {
          byBin_.erase(binIt);
        }
      }
    }
  }

  Pye3dCamera camera_;
  double confidenceThreshold_ = 0.0;
  int horizontalBins_ = 10;
  int verticalBins_ = 8;
  std::int64_t totalBins_ = 80;
  int perBinLimit_ = 30;
  int forgetObservationCount_ = 300;
  double forgetSeconds_ = 5.0;
  double pixelsPerBin_ = 64.0;
  std::uint64_t nextId_ = 1;
  std::map<std::int64_t, std::deque<Observation>> byBin_;
  std::vector<Observation> byTime_;
};

Observation makeObservation(const Pye3dInput &input, const Pye3dCamera &camera, const Pye3dConfig &config) {
  Observation obs;
  obs.ellipse.center = cv::Point2d(input.ellipse.cx - input.width * 0.5, input.ellipse.cy - input.height * 0.5);
  obs.ellipse.majorRadius = input.ellipse.majorRadius;
  obs.ellipse.minorRadius = input.ellipse.minorRadius;
  obs.ellipse.angleRadians = input.ellipse.thetaRadians;
  obs.confidence = 0.0;
  obs.confidence2d = input.confidence;
  obs.timestamp = input.timestampSeconds;

  if (!finitePoint2(obs.ellipse.center) ||
      !finite(obs.ellipse.majorRadius) || !finite(obs.ellipse.minorRadius) ||
      !finite(obs.ellipse.angleRadians) || !finite(obs.confidence) ||
      !finite(obs.timestamp) || !finite(camera.focalLength) ||
      !finite(config.eyeRadius) || obs.ellipse.majorRadius <= 0.0 ||
      obs.ellipse.minorRadius <= 0.0 || camera.focalLength <= 0.0 ||
      config.eyeRadius <= 0.0) {
    return obs;
  }

  auto circles = unprojectEllipse(obs.ellipse, camera.focalLength, 1.0);
  if (!circles || !finiteCircle((*circles)[0]) || !finiteCircle((*circles)[1])) {
    return obs;
  }
  obs.valid = true;
  obs.confidence = obs.confidence2d;
  obs.circlePair = *circles;

  const Circle3d &circle = obs.circlePair[0];
  cv::Point2d origin = projectPoint(circle.center, camera.focalLength);
  cv::Point2d target = projectPoint(circle.center + circle.normal, camera.focalLength);
  cv::Point2d direction = target - origin;
  double n = std::sqrt(direction.x * direction.x + direction.y * direction.y);
  if (n <= 1e-12 || !finite(n) || !finitePoint2(origin) || !finitePoint2(direction)) {
    obs.valid = false;
    return obs;
  }
  direction.x /= n;
  direction.y /= n;
  obs.gaze2d = Line2d{origin, direction};

  cv::Matx22d i2 = cv::Matx22d::eye();
  cv::Vec2d v(direction.x, direction.y);
  cv::Matx22d vv(v[0] * v[0], v[0] * v[1], v[1] * v[0], v[1] * v[1]);
  cv::Matx22d a = i2 - vv;
  obs.aux2d[0] = cv::Matx<double, 2, 3>(
      a(0, 0), a(0, 1), a(0, 0) * origin.x + a(0, 1) * origin.y,
      a(1, 0), a(1, 1), a(1, 0) * origin.x + a(1, 1) * origin.y);

  for (int i = 0; i < 2; ++i) {
    const Circle3d &c = obs.circlePair[static_cast<std::size_t>(i)];
    cv::Vec3d lineOrigin = c.center - c.normal * config.eyeRadius;
    cv::Vec3d lineDirection = normalize3(c.center);
    if (!finiteVec3(lineOrigin) || !finiteVec3(lineDirection)) {
      obs.valid = false;
      return obs;
    }

    cv::Matx33d i3 = cv::Matx33d::eye();
    cv::Matx33d vv3(
        lineDirection[0] * lineDirection[0], lineDirection[0] * lineDirection[1], lineDirection[0] * lineDirection[2],
        lineDirection[1] * lineDirection[0], lineDirection[1] * lineDirection[1], lineDirection[1] * lineDirection[2],
        lineDirection[2] * lineDirection[0], lineDirection[2] * lineDirection[1], lineDirection[2] * lineDirection[2]);
    cv::Matx33d m = i3 - vv3;
    cv::Vec3d rhs = multiply33(m, lineOrigin);
    if (!finiteVec3(rhs)) {
      obs.valid = false;
      return obs;
    }
    obs.aux3d[static_cast<std::size_t>(i)] = cv::Matx<double, 3, 4>(
        m(0, 0), m(0, 1), m(0, 2), rhs[0],
        m(1, 0), m(1, 1), m(1, 2), rhs[1],
        m(2, 0), m(2, 1), m(2, 2), rhs[2]);
  }

  if (!finiteLine2d(obs.gaze2d)) {
    obs.valid = false;
  }
  return obs;
}

class ModelUpdateSchedule {
public:
  ModelUpdateSchedule(double updateInterval, double warmupDuration)
      : updateInterval_(finite(updateInterval) ? std::max(0.0, updateInterval) : 1.0),
        warmupDuration_(finite(warmupDuration) ? std::max(0.0, warmupDuration) : 5.0) {}

  void reset() {
    warmupStarted_ = false;
    warmupStart_ = 0.0;
    lastUpdate_ = std::nullopt;
  }

  bool isUpdateDue(double currentTime) {
    if (!finite(currentTime)) {
      return false;
    }
    if (!warmupStarted_) {
      warmupStarted_ = true;
      warmupStart_ = currentTime;
      return true;
    }
    if (currentTime - warmupStart_ < warmupDuration_) {
      return true;
    }
    if (!lastUpdate_) {
      lastUpdate_ = currentTime;
      return true;
    }
    if (currentTime - *lastUpdate_ > updateInterval_) {
      lastUpdate_ = currentTime;
      return true;
    }
    return false;
  }

private:
  double updateInterval_ = 1.0;
  double warmupDuration_ = 5.0;
  bool warmupStarted_ = false;
  double warmupStart_ = 0.0;
  std::optional<double> lastUpdate_;
};

class ReferenceKalmanFilter {
public:
  ReferenceKalmanFilter() {
    reset();
  }

  void reset() {
    statePost_ = cv::Matx<double, 7, 1>(0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 2.0);
    errorCovPost_ = cv::Matx<double, 7, 7>::eye();
    statePre_ = statePost_;
    errorCovPre_ = errorCovPost_;
    lastCall_ = -1.0;
  }

  cv::Vec3d predict(double timestamp) {
    if (lastCall_ != -1.0 && timestamp > lastCall_) {
      double dt = timestamp - lastCall_;
      cv::Matx<double, 7, 7> transition = cv::Matx<double, 7, 7>::eye();
      transition(0, 2) = dt;
      transition(0, 4) = 0.5 * dt * dt;
      transition(1, 3) = dt;
      transition(1, 5) = 0.5 * dt * dt;
      transition(2, 4) = dt;
      transition(3, 5) = dt;
      statePre_ = transition * statePost_;
      errorCovPre_ = transition * errorCovPost_ * transition.t() +
                     cv::Matx<double, 7, 7>::eye() * 1e-4;
      statePost_ = statePre_;
      errorCovPost_ = errorCovPre_;
      lastCall_ = timestamp;
      return cv::Vec3d(statePre_(0, 0), statePre_(1, 0), statePre_(6, 0));
    }

    lastCall_ = timestamp;
    return cv::Vec3d(-CV_PI * 0.5, CV_PI * 0.5, 0.0);
  }

  void correct(double phi, double theta, double radius) {
    cv::Matx<double, 3, 7> measurement = cv::Matx<double, 3, 7>::zeros();
    measurement(0, 0) = 1.0;
    measurement(1, 1) = 1.0;
    measurement(2, 6) = 1.0;
    cv::Matx<double, 3, 3> measurementNoise = cv::Matx<double, 3, 3>::eye() * 1e-5;
    measurementNoise(2, 2) = 0.1;
    cv::Matx<double, 3, 1> z(phi, theta, radius);
    cv::Matx<double, 3, 1> innovation = z - measurement * statePre_;
    cv::Matx<double, 3, 3> innovationCov =
        measurement * errorCovPre_ * measurement.t() + measurementNoise;
    cv::Matx<double, 3, 3> innovationCovInv;
    cv::invert(innovationCov, innovationCovInv, cv::DECOMP_SVD);
    cv::Matx<double, 7, 3> gain = errorCovPre_ * measurement.t() * innovationCovInv;
    statePost_ = statePre_ + gain * innovation;
    errorCovPost_ =
        (cv::Matx<double, 7, 7>::eye() - gain * measurement) * errorCovPre_;
  }

private:
  cv::Matx<double, 7, 1> statePost_;
  cv::Matx<double, 7, 7> errorCovPost_;
  cv::Matx<double, 7, 1> statePre_;
  cv::Matx<double, 7, 7> errorCovPre_;
  double lastCall_ = -1.0;
};

std::optional<cv::Vec3d> nearestPointOnSphereToLineImpl(const cv::Vec3d &sphereCenter,
                                                        double sphereRadius,
                                                        const cv::Vec3d &lineOrigin,
                                                        const cv::Vec3d &lineDirection) {
  if (!finiteVec3(sphereCenter) || !finiteVec3(lineOrigin) ||
      !finiteVec3(lineDirection) || !finite(sphereRadius) || sphereRadius <= 0.0) {
    return std::nullopt;
  }

  cv::Vec3d direction = normalize3(lineDirection);
  if (!finiteVec3(direction)) {
    return std::nullopt;
  }

  cv::Vec3d originToCenter = lineOrigin - sphereCenter;
  double b = 2.0 * originToCenter.dot(direction);
  double c = originToCenter.dot(originToCenter) - sphereRadius * sphereRadius;
  double discriminant = b * b - 4.0 * c;
  if (finite(discriminant) && discriminant >= 0.0) {
    double sqrtDiscriminant = std::sqrt(discriminant);
    double roots[2] = {
        (-b - sqrtDiscriminant) * 0.5,
        (-b + sqrtDiscriminant) * 0.5};
    double bestT = std::min(roots[0], roots[1]);
    if (finite(bestT)) {
      cv::Vec3d intersection = lineOrigin + direction * bestT;
      if (finiteVec3(intersection)) {
        return intersection;
      }
    }
  }

  cv::Vec3d delta = sphereCenter - lineOrigin;
  cv::Vec3d closest = lineOrigin + direction * delta.dot(direction);
  cv::Vec3d radial = closest - sphereCenter;
  if (!finiteVec3(radial) || norm3(radial) <= 1e-12) {
    radial = -direction;
  }
  return sphereCenter + normalize3(radial, -direction) * sphereRadius;
}

class TwoSphereModel {
public:
  enum class StorageKind {
    Recent,
    BinnedLongTerm,
    BinnedUltraLongTerm,
  };

  TwoSphereModel(Pye3dCamera camera, Pye3dConfig config, StorageKind storageKind)
      : camera_(camera),
        config_(config),
        sphereCenter_(config.defaultSphereCenter),
        correctedSphereCenter_(config.defaultSphereCenter),
        refractionizer_(config.refractionModelDir) {
    correctedSphereCenter_ = refractionizer_.correctSphereCenter(sphereCenter_);
    projectedSphereCenter_ = finiteVec3(sphereCenter_) ? projectPoint(sphereCenter_, camera_.focalLength)
                                                       : cv::Point2d(0.0, 0.0);
    if (storageKind == StorageKind::Recent) {
      recentStorage_ =
          std::make_unique<RecentObservationStorage>(config_.thresholdShortTerm, config_.shortTermBufferSize);
    } else {
      int forgetObservationCount = config_.longTermForgetObservationCount;
      double forgetSeconds = config_.longTermForgetSeconds;
      if (storageKind == StorageKind::BinnedUltraLongTerm) {
        forgetObservationCount = std::max(1, config_.longTermForgetObservationCount * 2);
        forgetSeconds = config_.ultraLongTermForgetSeconds;
      }
      binnedStorage_ = std::make_unique<BinnedObservationStorage>(
          camera_,
          config_.thresholdLongTerm,
          config_.longTermBinCountHorizontal,
          config_.longTermBufferSizePerBin,
          forgetObservationCount,
          forgetSeconds);
    }
  }

  void addObservation(const Observation &obs) {
    if (!obs.valid) {
      return;
    }
    if (recentStorage_) {
      recentStorage_->add(obs);
    } else if (binnedStorage_) {
      binnedStorage_->add(obs);
    }
  }

  int observationCount() const {
    if (recentStorage_) {
      return recentStorage_->count();
    }
    if (binnedStorage_) {
      return binnedStorage_->count();
    }
    return 0;
  }

  cv::Vec3d sphereCenter() const { return sphereCenter_; }
  cv::Vec3d correctedSphereCenter() const { return correctedSphereCenter_; }
  cv::Point2d projectedSphereCenter() const { return projectedSphereCenter_; }

  void setSphereCenter(cv::Vec3d center, cv::Point2d projected) {
    if (!finiteVec3(center)) {
      return;
    }
    sphereCenter_ = center;
    correctedSphereCenter_ = refractionizer_.correctSphereCenter(sphereCenter_);
    projectedSphereCenter_ = finitePoint2(projected)
                                 ? projected
                                 : projectPoint(sphereCenter_, camera_.focalLength);
  }

  double meanObservationCircularity() const {
    std::vector<Observation> observations = values();
    if (observations.empty()) {
      return std::numeric_limits<double>::quiet_NaN();
    }
    double sum = 0.0;
    int count = 0;
    for (const Observation &obs : observations) {
      double circularity = ellipseCircularity(obs.ellipse);
      if (finite(circularity)) {
        sum += circularity;
        ++count;
      }
    }
    if (count == 0) {
      return std::numeric_limits<double>::quiet_NaN();
    }
    return sum / static_cast<double>(count);
  }

  cv::Point2d estimateSphereCenter2d() {
    std::vector<Observation> observations = values();
    if (observations.empty()) {
      projectedSphereCenter_ = finiteVec3(sphereCenter_) ? projectPoint(sphereCenter_, camera_.focalLength)
                                                         : cv::Point2d(0.0, 0.0);
      return projectedSphereCenter_;
    }

    cv::Matx22d lhs = cv::Matx22d::zeros();
    cv::Vec2d rhs(0.0, 0.0);
    for (const Observation &obs : observations) {
      const auto &a = obs.aux2d[0];
      lhs(0, 0) += a(0, 0);
      lhs(0, 1) += a(0, 1);
      lhs(1, 0) += a(1, 0);
      lhs(1, 1) += a(1, 1);
      rhs[0] += a(0, 2);
      rhs[1] += a(1, 2);
    }

    cv::Matx22d inv = cv::Matx22d::zeros();
    cv::invert(lhs, inv, cv::DECOMP_SVD);
    cv::Vec2d center(inv(0, 0) * rhs[0] + inv(0, 1) * rhs[1],
                     inv(1, 0) * rhs[0] + inv(1, 1) * rhs[1]);
    if (finite(center[0]) && finite(center[1])) {
      projectedSphereCenter_ = cv::Point2d(center[0], center[1]);
    } else {
      projectedSphereCenter_ = finiteVec3(sphereCenter_) ? projectPoint(sphereCenter_, camera_.focalLength)
                                                         : cv::Point2d(0.0, 0.0);
    }
    return projectedSphereCenter_;
  }

  cv::Vec3d estimateSphereCenter(cv::Point2d projected, cv::Vec3d prior, double priorStrength) {
    std::vector<Observation> observations = values();
    if (observations.empty()) {
      sphereCenter_ = config_.defaultSphereCenter;
      correctedSphereCenter_ = refractionizer_.correctSphereCenter(sphereCenter_);
      projectedSphereCenter_ = finitePoint2(projected) ? projected : cv::Point2d(0.0, 0.0);
      return sphereCenter_;
    }

    if (finitePoint2(projected)) {
      projectedSphereCenter_ = projected;
    }

    cv::Matx33d lhs = cv::Matx33d::zeros();
    cv::Vec3d rhs(0.0, 0.0, 0.0);
    for (const Observation &obs : observations) {
      int idx = disambiguationIndex(obs, projectedSphereCenter_);
      const auto &a = obs.aux3d[static_cast<std::size_t>(idx)];
      for (int r = 0; r < 3; ++r) {
        for (int c = 0; c < 3; ++c) {
          lhs(r, c) += a(r, c);
        }
        rhs[r] += a(r, 3);
      }
    }

    if (finite(priorStrength) && priorStrength > 0.0 && finiteVec3(prior)) {
      lhs += cv::Matx33d::eye() * priorStrength;
      rhs += prior * priorStrength;
    }

    cv::Matx33d inv = cv::Matx33d::zeros();
    cv::invert(lhs, inv, cv::DECOMP_SVD);
    cv::Vec3d estimate = multiply33(inv, rhs);
    if (!finiteVec3(estimate)) {
      estimate = config_.defaultSphereCenter;
    }
    sphereCenter_ = estimate;
    correctedSphereCenter_ = refractionizer_.correctSphereCenter(sphereCenter_);
    return sphereCenter_;
  }

  Circle3d predictPupilCircle(const Observation &obs) const {
    if (!obs.valid || !finiteVec3(sphereCenter_) ||
        !finite(config_.eyeRadius) || config_.eyeRadius <= 0.0) {
      return Circle3d{};
    }

    Circle3d circle = disambiguateCircle(obs.circlePair);
    if (!finiteCircle(circle)) {
      return Circle3d{};
    }

    double unprojectionDepth = norm3(circle.center);
    if (!finite(unprojectionDepth) || unprojectionDepth <= 1e-12) {
      return Circle3d{};
    }

    cv::Vec3d direction = normalize3(circle.center);
    auto nearest = nearestPointOnSphereToLine(
        sphereCenter_, config_.eyeRadius, cv::Vec3d(0.0, 0.0, 0.0), direction);
    if (!nearest || !finiteVec3(*nearest)) {
      return Circle3d{};
    }

    Circle3d pupilCircle;
    pupilCircle.center = *nearest;
    pupilCircle.normal = normalize3(pupilCircle.center - sphereCenter_);
    pupilCircle.radius = norm3(pupilCircle.center) / unprojectionDepth;
    if (!finiteCircle(pupilCircle)) {
      return Circle3d{};
    }
    return pupilCircle;
  }

  Circle3d applyRefractionCorrection(const Circle3d &circle) const {
    return refractionizer_.correctPupilCircle(
        sphereCenter_,
        correctedSphereCenter_,
        circle,
        config_.eyeRadius);
  }

private:
  std::vector<Observation> values() const {
    if (recentStorage_) {
      return recentStorage_->observations();
    }
    if (binnedStorage_) {
      return binnedStorage_->observations();
    }
    return {};
  }

  int disambiguationIndex(const Observation &obs, cv::Point2d sphereCenter2d) const {
    cv::Point2d toCenter = sphereCenter2d - obs.gaze2d.origin;
    double dot = toCenter.x * obs.gaze2d.direction.x + toCenter.y * obs.gaze2d.direction.y;
    if (!finite(dot)) {
      return 0;
    }
    return dot < 0.0 ? 0 : 1;
  }

  Circle3d disambiguateCircle(const std::array<Circle3d, 2> &pair) const {
    if (!finiteCircle(pair[0]) || !finiteCircle(pair[1])) {
      return Circle3d{};
    }

    cv::Point2d circleCenter = projectPoint(pair[0].center, camera_.focalLength);
    cv::Point2d normalEnd = projectPoint(pair[0].center + pair[0].normal, camera_.focalLength);
    cv::Point2d circleNormal(normalEnd.x - circleCenter.x, normalEnd.y - circleCenter.y);
    double n = std::sqrt(circleNormal.x * circleNormal.x + circleNormal.y * circleNormal.y);
    if (!finite(n) || n <= 1e-12) {
      return pair[0];
    }
    circleNormal.x /= n;
    circleNormal.y /= n;

    cv::Point2d sphereProjected = projectPoint(sphereCenter_, camera_.focalLength);
    double dot = (circleCenter.x - sphereProjected.x) * circleNormal.x +
                 (circleCenter.y - sphereProjected.y) * circleNormal.y;
    if (!finite(dot)) {
      return pair[0];
    }
    return dot >= 0.0 ? pair[0] : pair[1];
  }

  static std::optional<cv::Vec3d> nearestPointOnSphereToLine(const cv::Vec3d &sphereCenter,
                                                             double sphereRadius,
                                                             const cv::Vec3d &lineOrigin,
                                                             const cv::Vec3d &lineDirection) {
    return nearestPointOnSphereToLineImpl(sphereCenter, sphereRadius, lineOrigin, lineDirection);
  }

  Pye3dCamera camera_;
  Pye3dConfig config_;
  cv::Vec3d sphereCenter_;
  cv::Vec3d correctedSphereCenter_;
  cv::Point2d projectedSphereCenter_;
  Refractionizer refractionizer_;
  std::unique_ptr<RecentObservationStorage> recentStorage_;
  std::unique_ptr<BinnedObservationStorage> binnedStorage_;
};

Pye3dResult baseResult(const Pye3dInput &input, const Pye3dConfig &config, const std::string &status) {
  Pye3dResult result;
  result.valid = false;
  result.status = status;
  result.sequence = input.sequence;
  result.timestampSeconds = input.timestampSeconds;
  result.confidence = input.confidence;
  result.sphereCenter = config.defaultSphereCenter;
  result.sphereRadius = config.eyeRadius;
  return result;
}

} // namespace

namespace test_detail {

std::optional<cv::Vec3d> nearestPointOnSphereToLineForTest(const cv::Vec3d &sphereCenter,
                                                           double sphereRadius,
                                                           const cv::Vec3d &lineOrigin,
                                                           const cv::Vec3d &lineDirection) {
  return nearestPointOnSphereToLineImpl(sphereCenter, sphereRadius, lineOrigin, lineDirection);
}

std::vector<double> binnedObservationTimestampsAfterAddsForTest(const std::vector<double> &timestamps,
                                                                int forgetObservationCount,
                                                                double forgetSeconds) {
  BinnedObservationStorage storage(
      Pye3dCamera{808.72, 640, 480},
      0.7,
      4,
      20,
      forgetObservationCount,
      forgetSeconds);
  for (std::size_t i = 0; i < timestamps.size(); ++i) {
    Observation obs;
    obs.valid = true;
    obs.ellipse.center = cv::Point2d(-100.0 + static_cast<double>(i) * 10.0, 0.0);
    obs.ellipse.majorRadius = 34.0;
    obs.ellipse.minorRadius = 22.0;
    obs.ellipse.angleRadians = 0.0;
    obs.confidence = 0.99;
    obs.confidence2d = 0.99;
    obs.timestamp = timestamps[i];
    storage.add(obs);
  }

  std::vector<double> retained;
  for (const Observation &obs : storage.observations()) {
    retained.push_back(obs.timestamp);
  }
  return retained;
}

std::int64_t binnedObservationIndexForTest(double ellipseCenterX,
                                           double ellipseCenterY,
                                           int width,
                                           int height,
                                           int horizontalBins) {
  BinnedObservationStorage storage(
      Pye3dCamera{808.72, width, height},
      0.7,
      horizontalBins,
      20,
      300,
      5.0);
  Observation obs;
  obs.valid = true;
  obs.ellipse.center = cv::Point2d(ellipseCenterX, ellipseCenterY);
  obs.ellipse.majorRadius = 34.0;
  obs.ellipse.minorRadius = 22.0;
  obs.ellipse.angleRadians = 0.0;
  obs.confidence = 0.99;
  obs.timestamp = 0.0;
  return storage.binIndexForTest(obs);
}

cv::Vec3d finiteNegativeZSphereEstimateForTest() {
  Pye3dConfig config;
  config.thresholdShortTerm = 0.0;
  config.applyRefractionCorrection = false;
  TwoSphereModel model(Pye3dCamera{808.72, 640, 480}, config, TwoSphereModel::StorageKind::Recent);

  Observation obs;
  obs.valid = true;
  obs.ellipse.center = cv::Point2d(0.0, 0.0);
  obs.ellipse.majorRadius = 34.0;
  obs.ellipse.minorRadius = 22.0;
  obs.ellipse.angleRadians = 0.0;
  obs.confidence = 0.99;
  obs.timestamp = 0.0;
  obs.gaze2d = Line2d{cv::Point2d(0.0, 0.0), cv::Point2d(1.0, 0.0)};
  cv::Matx<double, 3, 4> estimateSystem(
      1.0, 0.0, 0.0, 1.0,
      0.0, 1.0, 0.0, 2.0,
      0.0, 0.0, 1.0, -3.0);
  obs.aux3d[0] = estimateSystem;
  obs.aux3d[1] = estimateSystem;
  model.addObservation(obs);
  return model.estimateSphereCenter(cv::Point2d(0.0, 0.0), cv::Vec3d(0.0, 0.0, 0.0), 0.0);
}

cv::Vec3d stabilizedSphereCenterForTest(const cv::Vec3d &current,
                                        const cv::Vec3d &candidate,
                                        double deadbandMm,
                                        double gain,
                                        double maxStepMm) {
  return stabilizedSphereCenter(current, candidate, deadbandMm, gain, maxStepMm);
}

cv::Vec3d boundedStabilizedSphereCenterForTest(const cv::Vec3d &current,
                                               const cv::Vec3d &candidate,
                                               const cv::Vec3d &calibrationReference,
                                               double deadbandMm,
                                               double gain,
                                               double maxStepMm,
                                               double maxCompensationMm) {
  return boundedStabilizedSphereCenter(
      current, candidate, calibrationReference, deadbandMm, gain, maxStepMm,
      maxCompensationMm);
}

} // namespace test_detail

class Pye3dDetector::Impl final : public cv::Algorithm {
  enum class EyeModelMode {
    Adaptive,
    Frozen,
    Stabilized,
  };

public:
  Impl(Pye3dCamera camera, Pye3dConfig config)
      : camera_(camera),
        config_(config),
        shortTerm_(camera_, config_, TwoSphereModel::StorageKind::Recent),
        longTerm_(camera_, config_, TwoSphereModel::StorageKind::BinnedLongTerm),
        ultraLongTerm_(camera_, config_, TwoSphereModel::StorageKind::BinnedUltraLongTerm),
        longSchedule_(config_.modelUpdateIntervalLongTerm, config_.modelWarmupDuration),
        ultraLongSchedule_(config_.modelUpdateIntervalUltraLongTerm, config_.modelWarmupDuration) {}

  void reset() {
    resetModels();
  }

  void resetCamera(Pye3dCamera camera) {
    camera_ = camera;
    resetModels();
  }

  void setLowConfidenceSearch(std::shared_ptr<Pye3dLowConfidenceSearch> search) {
    lowConfidenceSearch_ = std::move(search);
  }

  void setGazeCorrection(std::shared_ptr<Pye3dGazeCorrection> correction) {
    gazeCorrection_ = std::move(correction);
  }

  bool freezeEyeModel() {
    if (longTerm_.observationCount() == 0 || !finiteVec3(longTerm_.sphereCenter())) {
      return false;
    }
    clearCalibrationReference();
    eyeModelMode_ = EyeModelMode::Frozen;
    stabilizedStartTimestamp_.reset();
    shortTerm_.setSphereCenter(longTerm_.sphereCenter(),
                               longTerm_.projectedSphereCenter());
    return true;
  }

  bool stabilizeEyeModel() {
    if (longTerm_.observationCount() == 0 || !finiteVec3(longTerm_.sphereCenter())) {
      return false;
    }
    eyeModelMode_ = EyeModelMode::Stabilized;
    stabilizedStartTimestamp_.reset();
    calibrationLongTermSphereCenter_ = longTerm_.sphereCenter();
    calibrationUltraLongTermSphereCenter_ = ultraLongTerm_.sphereCenter();
    stabilizedCandidateOffsetMm_ = 0.0;
    stabilizedSlipWarningOffsetMm_ = 0.0;
    stabilizedSlipWarningConsecutiveUpdates_ = 0;
    stabilizedSlipWarningLatched_ = false;
    shortTerm_.setSphereCenter(longTerm_.sphereCenter(),
                               longTerm_.projectedSphereCenter());
    return true;
  }

  void resumeEyeModel() {
    eyeModelMode_ = EyeModelMode::Adaptive;
    stabilizedStartTimestamp_.reset();
    clearCalibrationReference();
  }

  bool refreshEyeModel() {
    if (longTerm_.observationCount() == 0 || ultraLongTerm_.observationCount() == 0) {
      return false;
    }

    cv::Point2d ultraProjected = ultraLongTerm_.estimateSphereCenter2d();
    cv::Vec3d ultraCenter =
        ultraLongTerm_.estimateSphereCenter(ultraProjected, config_.defaultSphereCenter, 0.0);
    cv::Point2d longProjected = longTerm_.estimateSphereCenter2d();
    cv::Vec3d longCenter =
        longTerm_.estimateSphereCenter(longProjected, ultraLongTerm_.sphereCenter(), 0.1);
    if (!finiteVec3(ultraCenter) || !finiteVec3(longCenter)) {
      return false;
    }

    eyeModelMode_ = EyeModelMode::Frozen;
    stabilizedStartTimestamp_.reset();
    clearCalibrationReference();
    shortTerm_.setSphereCenter(longTerm_.sphereCenter(),
                               longTerm_.projectedSphereCenter());
    kalmanFilter_.reset();
    return true;
  }

  bool eyeModelFrozen() const {
    return eyeModelMode_ == EyeModelMode::Frozen;
  }

  Pye3dResult updateAndDetect(const Pye3dInput &input) {
    if (input.width <= 0 || input.height <= 0 ||
        !finite(input.timestampSeconds) || !finite(input.confidence) ||
        !finite(camera_.focalLength) || camera_.focalLength <= 0.0) {
      return baseResult(input, config_, "invalid_input");
    }
    if (!input.ellipse.valid || input.ellipse.majorRadius <= 0.0 || input.ellipse.minorRadius <= 0.0) {
      return baseResult(input, config_, "invalid_ellipse");
    }
    if (!finite(input.ellipse.cx) || !finite(input.ellipse.cy) ||
        !finite(input.ellipse.majorRadius) || !finite(input.ellipse.minorRadius) ||
        !finite(input.ellipse.thetaRadians)) {
      return baseResult(input, config_, "invalid_input");
    }
    if (!finite(config_.eyeRadius) || config_.eyeRadius <= 0.0 || !finiteVec3(config_.defaultSphereCenter)) {
      return baseResult(input, config_, "invalid_model");
    }

    Observation obs = makeObservation(input, camera_, config_);
    shortTerm_.addObservation(obs);

    bool stabilizedModelReady = true;
    if (eyeModelMode_ == EyeModelMode::Stabilized) {
      if (!stabilizedStartTimestamp_) {
        stabilizedStartTimestamp_ = obs.timestamp;
      }
      const double warmupDuration = finite(config_.stabilizedModelWarmupDuration)
                                        ? std::max(0.0, config_.stabilizedModelWarmupDuration)
                                        : 3.0;
      stabilizedModelReady = obs.timestamp >= *stabilizedStartTimestamp_ &&
                             obs.timestamp - *stabilizedStartTimestamp_ >= warmupDuration;
    }

    // Stabilized-mode warmup is a settling window after calibration. Keep its
    // observations out of the persistent stores so a one-off glasses nudge
    // cannot be applied later when long-term fitting resumes.
    if (eyeModelMode_ != EyeModelMode::Stabilized || stabilizedModelReady) {
      longTerm_.addObservation(obs);
      ultraLongTerm_.addObservation(obs);
    }

    const bool modelUpdatesAllowed =
        eyeModelMode_ == EyeModelMode::Adaptive ||
        (eyeModelMode_ == EyeModelMode::Stabilized && stabilizedModelReady);
    const bool shortTermUpdatesAllowed = eyeModelMode_ == EyeModelMode::Adaptive;
    if (modelUpdatesAllowed && shortTerm_.observationCount() > 0 &&
        longTerm_.observationCount() > 0 &&
        ultraLongTerm_.observationCount() > 0) {
      if (ultraLongSchedule_.isUpdateDue(obs.timestamp)) {
        const cv::Vec3d previousCenter = ultraLongTerm_.sphereCenter();
        const cv::Point2d previousProjected = ultraLongTerm_.projectedSphereCenter();
        cv::Point2d ultraProjected = ultraLongTerm_.estimateSphereCenter2d();
        const cv::Vec3d candidateCenter =
            ultraLongTerm_.estimateSphereCenter(ultraProjected, config_.defaultSphereCenter, 0.0);
        if (eyeModelMode_ == EyeModelMode::Stabilized) {
          const cv::Vec3d stableCenter = boundedStabilizedSphereCenter(
              previousCenter, candidateCenter,
              calibrationUltraLongTermSphereCenter_.value_or(previousCenter),
              config_.stabilizedModelCenterDeadbandMm,
              config_.stabilizedModelUpdateGain,
              config_.stabilizedModelMaxStepMm,
              config_.stabilizedModelMaxCompensationMm);
          const double candidateDistance = norm3(candidateCenter - previousCenter);
          const double stableDistance = norm3(stableCenter - previousCenter);
          const double blend = candidateDistance > 1e-12
                                   ? std::clamp(stableDistance / candidateDistance, 0.0, 1.0)
                                   : 0.0;
          ultraLongTerm_.setSphereCenter(
              stableCenter,
              previousProjected + (ultraProjected - previousProjected) * blend);
        }
      }

      if (longSchedule_.isUpdateDue(obs.timestamp)) {
        const cv::Vec3d previousCenter = longTerm_.sphereCenter();
        const cv::Point2d previousProjected = longTerm_.projectedSphereCenter();
        cv::Point2d longProjected = longTerm_.estimateSphereCenter2d();
        const cv::Vec3d candidateCenter =
            longTerm_.estimateSphereCenter(longProjected, ultraLongTerm_.sphereCenter(), 0.1);
        if (eyeModelMode_ == EyeModelMode::Stabilized) {
          updateStabilizedSlipState(candidateCenter);
          const cv::Vec3d stableCenter = boundedStabilizedSphereCenter(
              previousCenter, candidateCenter,
              calibrationLongTermSphereCenter_.value_or(previousCenter),
              config_.stabilizedModelCenterDeadbandMm,
              config_.stabilizedModelUpdateGain,
              config_.stabilizedModelMaxStepMm,
              config_.stabilizedModelMaxCompensationMm);
          const double candidateDistance = norm3(candidateCenter - previousCenter);
          const double stableDistance = norm3(stableCenter - previousCenter);
          const double blend = candidateDistance > 1e-12
                                   ? std::clamp(stableDistance / candidateDistance, 0.0, 1.0)
                                   : 0.0;
          longTerm_.setSphereCenter(
              stableCenter,
              previousProjected + (longProjected - previousProjected) * blend);
          shortTerm_.setSphereCenter(longTerm_.sphereCenter(),
                                     longTerm_.projectedSphereCenter());
        }
      }

      if (shortTermUpdatesAllowed) {
        cv::Point2d shortProjected = longTerm_.projectedSphereCenter();
        if (!finitePoint2(shortProjected)) {
          shortProjected = shortTerm_.estimateSphereCenter2d();
        }
        shortTerm_.estimateSphereCenter(
            shortProjected,
            longTerm_.sphereCenter(),
            sigmoid(shortTerm_.meanObservationCircularity()));
      }
    }

    cv::Vec3d kalmanState = kalmanFilter_.predict(obs.timestamp);
    cv::Vec3d kalmanNormal = normalize3(sph2cart(kalmanState[0], kalmanState[1]));
    Circle3d kalmanCircle;
    kalmanCircle.normal = kalmanNormal;
    kalmanCircle.center = shortTerm_.sphereCenter() + kalmanNormal * config_.eyeRadius;
    kalmanCircle.radius = kalmanState[2];

    Circle3d outputCircle;
    double outputConfidence = obs.confidence;
    if (obs.confidence > config_.thresholdSwirski) {
      Circle3d longCircle = longTerm_.predictPupilCircle(obs);
      outputCircle = longCircle;
      if (eyeModelMode_ == EyeModelMode::Adaptive) {
        Circle3d shortCircle = shortTerm_.predictPupilCircle(obs);
        if (finiteCircle(shortCircle)) {
          outputCircle.normal = shortCircle.normal;
        }
      }
    } else if (lowConfidenceSearch_) {
      outputConfidence = 0.0;
      Pye3dCircle prediction;
      prediction.center = kalmanCircle.center;
      prediction.normal = kalmanCircle.normal;
      prediction.radius = kalmanCircle.radius;
      Pye3dSearchResult searchResult =
          lowConfidenceSearch_->search(input.grayFrame, prediction, camera_, config_);
      if (searchResult.valid) {
        outputCircle.center = searchResult.circle.center;
        outputCircle.normal = searchResult.circle.normal;
        outputCircle.radius = searchResult.circle.radius;
        outputConfidence = searchResult.confidence;
      }
    } else {
      outputConfidence = 0.0;
      EdgeSearchData edgeData = getEdges(
          input.grayFrame,
          kalmanCircle.normal,
          kalmanCircle.radius,
          longTerm_.sphereCenter(),
          config_.eyeRadius,
          camera_.focalLength,
          Pye3dCamera{camera_.focalLength, input.width, input.height},
          2.5);
      if (!edgeData.edges.empty()) {
        std::vector<cv::Vec3d> edgesOnSphere = unprojectEdgesToSphere(
            edgeData.edges,
            camera_.focalLength,
            longTerm_.sphereCenter(),
            config_.eyeRadius,
            input.width,
            input.height);
        SphereSearchResult search = searchOnSphere(
            edgesOnSphere,
            kalmanCircle.normal,
            kalmanCircle.radius,
            longTerm_.sphereCenter(),
            config_.eyeRadius,
            camera_.focalLength);
        Circle3d searchedCircle;
        searchedCircle.center = longTerm_.sphereCenter() + search.gazeVector * config_.eyeRadius;
        searchedCircle.normal = search.gazeVector;
        searchedCircle.radius = search.pupilRadius;
        if (finiteReferenceCircle(searchedCircle)) {
          outputCircle = searchedCircle;
          if (finiteCircle(outputCircle)) {
            if (auto ellipse2d = projectCircle(outputCircle, camera_.focalLength)) {
              double circumference = ellipseCircumference(*ellipse2d);
              if (finite(circumference) && circumference > 0.0) {
                outputConfidence =
                    std::clamp(static_cast<double>(search.inliers.size()) / circumference, 0.0, 1.0) * 0.6;
              } else {
                outputConfidence = 0.0;
              }
            } else {
              outputConfidence = 0.0;
            }
          } else {
            outputConfidence = 0.0;
          }
        }
      }
    }
    if (!finiteReferenceCircle(outputCircle)) {
      return baseResult(input, config_, "invalid_model");
    }
    outputCircle.normal = outwardCircleNormal(outputCircle.normal, outputCircle.center, longTerm_.sphereCenter());
    if (outputConfidence > config_.thresholdKalman) {
      double phi = 0.0;
      double theta = 0.0;
      cart2sph(outputCircle.normal, &phi, &theta);
      kalmanFilter_.correct(phi, theta, outputCircle.radius);
    }

    Circle3d uncorrectedCircle = outputCircle;
    Circle3d resultCircle = outputCircle;
    cv::Vec3d resultSphereCenter = longTerm_.sphereCenter();
    if (config_.applyRefractionCorrection) {
      resultCircle = longTerm_.applyRefractionCorrection(uncorrectedCircle);
      resultSphereCenter = longTerm_.correctedSphereCenter();
    }
    resultCircle.normal = outwardCircleNormal(resultCircle.normal, resultCircle.center, resultSphereCenter);
    if (!finiteReferenceCircle(resultCircle) || !finiteVec3(resultSphereCenter)) {
      return baseResult(input, config_, "invalid_model");
    }

    Pye3dResult result = baseResult(input, config_, "ok");
    result.valid = true;
    result.confidence = outputConfidence;
    if (eyeModelMode_ == EyeModelMode::Stabilized &&
        calibrationLongTermSphereCenter_) {
      result.calibrationReferenceActive = true;
      result.calibrationModelOffsetMm =
          norm3(longTerm_.sphereCenter() - *calibrationLongTermSphereCenter_);
      result.calibrationModelCandidateOffsetMm =
          stabilizedSlipWarningLatched_ ? stabilizedSlipWarningOffsetMm_
                                        : stabilizedCandidateOffsetMm_;
      result.calibrationModelMaxCompensationMm =
          finite(config_.stabilizedModelMaxCompensationMm)
              ? std::max(0.0, config_.stabilizedModelMaxCompensationMm)
              : 0.0;
      result.calibrationModelSlipWarningThresholdMm =
          finite(config_.stabilizedModelSlipWarningThresholdMm)
              ? std::max(0.0, config_.stabilizedModelSlipWarningThresholdMm)
              : result.calibrationModelMaxCompensationMm;
      result.calibrationModelSlipWarning = stabilizedSlipWarningLatched_;
    }
    result.sphereCenter = resultSphereCenter;
    result.circleCenter = resultCircle.center;
    result.circleNormal = resultCircle.normal;
    result.circleRadius = resultCircle.radius;
    result.diameter3d = resultCircle.radius * 2.0;
    cart2sph(result.circleNormal, &result.phi, &result.theta);
    if (auto projectedSphere = projectSphere(longTerm_.sphereCenter(), config_.eyeRadius, camera_.focalLength)) {
      result.projectedSphere = toOutputEllipse(*projectedSphere, input.width, input.height);
    }
    if (auto projected = projectCircle(uncorrectedCircle, camera_.focalLength)) {
      result.projectedEllipse = toOutputEllipse(*projected, input.width, input.height);
    } else {
      result.projectedEllipse = Pye3dEllipse{};
    }
    if (!validModelResult(result)) {
      return baseResult(input, config_, "invalid_model");
    }
    result.modelConfidence = physiologicallyPlausible(result) ? 1.0 : 0.1;
    return result;
  }

private:
  void clearCalibrationReference() {
    calibrationLongTermSphereCenter_.reset();
    calibrationUltraLongTermSphereCenter_.reset();
    stabilizedCandidateOffsetMm_ = 0.0;
    stabilizedSlipWarningOffsetMm_ = 0.0;
    stabilizedSlipWarningConsecutiveUpdates_ = 0;
    stabilizedSlipWarningLatched_ = false;
  }

  void updateStabilizedSlipState(const cv::Vec3d &candidateCenter) {
    if (!calibrationLongTermSphereCenter_ || !finiteVec3(candidateCenter)) {
      stabilizedCandidateOffsetMm_ = 0.0;
      stabilizedSlipWarningConsecutiveUpdates_ = 0;
      if (!stabilizedSlipWarningLatched_) {
        stabilizedSlipWarningOffsetMm_ = 0.0;
      }
      return;
    }
    const double candidateOffset =
        norm3(candidateCenter - *calibrationLongTermSphereCenter_);
    if (!finite(candidateOffset)) {
      stabilizedCandidateOffsetMm_ = 0.0;
      stabilizedSlipWarningConsecutiveUpdates_ = 0;
      if (!stabilizedSlipWarningLatched_) {
        stabilizedSlipWarningOffsetMm_ = 0.0;
      }
      return;
    }
    stabilizedCandidateOffsetMm_ = candidateOffset;
    const double fallbackThreshold =
        finite(config_.stabilizedModelMaxCompensationMm)
            ? std::max(0.0, config_.stabilizedModelMaxCompensationMm)
            : 0.0;
    const double warningThreshold =
        finite(config_.stabilizedModelSlipWarningThresholdMm)
            ? std::max(0.0, config_.stabilizedModelSlipWarningThresholdMm)
            : fallbackThreshold;
    if (candidateOffset <= warningThreshold) {
      stabilizedSlipWarningConsecutiveUpdates_ = 0;
      if (!stabilizedSlipWarningLatched_) {
        stabilizedSlipWarningOffsetMm_ = 0.0;
      }
      return;
    }
    stabilizedSlipWarningOffsetMm_ =
        std::max(stabilizedSlipWarningOffsetMm_, candidateOffset);
    const int requiredUpdates =
        std::max(1, config_.stabilizedModelSlipWarningUpdateCount);
    if (stabilizedSlipWarningConsecutiveUpdates_ < requiredUpdates) {
      ++stabilizedSlipWarningConsecutiveUpdates_;
    }
    if (stabilizedSlipWarningConsecutiveUpdates_ >= requiredUpdates) {
      stabilizedSlipWarningLatched_ = true;
    }
  }

  void resetModels() {
    shortTerm_ = TwoSphereModel(camera_, config_, TwoSphereModel::StorageKind::Recent);
    longTerm_ = TwoSphereModel(camera_, config_, TwoSphereModel::StorageKind::BinnedLongTerm);
    ultraLongTerm_ = TwoSphereModel(camera_, config_, TwoSphereModel::StorageKind::BinnedUltraLongTerm);
    longSchedule_ = ModelUpdateSchedule(config_.modelUpdateIntervalLongTerm, config_.modelWarmupDuration);
    ultraLongSchedule_ =
        ModelUpdateSchedule(config_.modelUpdateIntervalUltraLongTerm, config_.modelWarmupDuration);
    kalmanFilter_.reset();
    eyeModelMode_ = EyeModelMode::Adaptive;
    stabilizedStartTimestamp_.reset();
    clearCalibrationReference();
  }

  Pye3dCamera camera_;
  Pye3dConfig config_;
  TwoSphereModel shortTerm_;
  TwoSphereModel longTerm_;
  TwoSphereModel ultraLongTerm_;
  ModelUpdateSchedule longSchedule_;
  ModelUpdateSchedule ultraLongSchedule_;
  ReferenceKalmanFilter kalmanFilter_;
  std::shared_ptr<Pye3dLowConfidenceSearch> lowConfidenceSearch_;
  std::shared_ptr<Pye3dGazeCorrection> gazeCorrection_;
  EyeModelMode eyeModelMode_ = EyeModelMode::Adaptive;
  std::optional<double> stabilizedStartTimestamp_;
  std::optional<cv::Vec3d> calibrationLongTermSphereCenter_;
  std::optional<cv::Vec3d> calibrationUltraLongTermSphereCenter_;
  double stabilizedCandidateOffsetMm_ = 0.0;
  double stabilizedSlipWarningOffsetMm_ = 0.0;
  int stabilizedSlipWarningConsecutiveUpdates_ = 0;
  bool stabilizedSlipWarningLatched_ = false;
};

Pye3dDetector::Pye3dDetector(Pye3dCamera camera, Pye3dConfig config)
    : impl_(std::make_unique<Impl>(camera, config)) {}

Pye3dDetector::~Pye3dDetector() = default;

void Pye3dDetector::reset() {
  impl_->reset();
}

void Pye3dDetector::resetCamera(Pye3dCamera camera) {
  impl_->resetCamera(camera);
}

void Pye3dDetector::setLowConfidenceSearch(std::shared_ptr<Pye3dLowConfidenceSearch> search) {
  impl_->setLowConfidenceSearch(std::move(search));
}

void Pye3dDetector::setGazeCorrection(std::shared_ptr<Pye3dGazeCorrection> correction) {
  impl_->setGazeCorrection(std::move(correction));
}

bool Pye3dDetector::freezeEyeModel() {
  return impl_->freezeEyeModel();
}

bool Pye3dDetector::stabilizeEyeModel() {
  return impl_->stabilizeEyeModel();
}

void Pye3dDetector::resumeEyeModel() {
  impl_->resumeEyeModel();
}

bool Pye3dDetector::refreshEyeModel() {
  return impl_->refreshEyeModel();
}

bool Pye3dDetector::eyeModelFrozen() const {
  return impl_->eyeModelFrozen();
}

Pye3dResult Pye3dDetector::updateAndDetect(const Pye3dInput &input) {
  return impl_->updateAndDetect(input);
}

Pye3dGazeRay2d projectGazeRay(const Pye3dResult &result,
                              const Pye3dCamera &camera,
                              double lengthMm) {
  Pye3dGazeRay2d ray;
  if (!result.valid || !finiteVec3(result.circleCenter) ||
      !finiteVec3(result.circleNormal) || !finite(camera.focalLength) ||
      !finite(lengthMm) || camera.focalLength <= 0.0 || camera.width <= 0 ||
      camera.height <= 0 || lengthMm <= 0.0) {
    return ray;
  }

  cv::Vec3d normal = outwardCircleNormal(result.circleNormal, result.circleCenter, result.sphereCenter);
  cv::Vec3d start = result.circleCenter;
  cv::Vec3d end = start + normal * lengthMm;
  if (std::abs(start[2]) <= 1e-12 || std::abs(end[2]) <= 1e-12 ||
      !finiteVec3(end)) {
    return ray;
  }

  cv::Point2d start2d = projectPoint(start, camera.focalLength);
  cv::Point2d end2d = projectPoint(end, camera.focalLength);
  if (!finitePoint2(start2d) || !finitePoint2(end2d)) {
    return ray;
  }

  ray.valid = true;
  ray.startX = start2d.x + camera.width * 0.5;
  ray.startY = start2d.y + camera.height * 0.5;
  ray.endX = end2d.x + camera.width * 0.5;
  ray.endY = end2d.y + camera.height * 0.5;
  return ray;
}

} // namespace pye3d
