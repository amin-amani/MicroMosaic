// Shared small types and 2D-affine helpers.
#pragma once
#include <opencv2/core.hpp>
#include <cmath>
#include <stdexcept>
#include <string>
#include <vector>

namespace pcb {

using Aff = cv::Matx23d;  // maps (x,y) -> (m00 x + m01 y + m02, m10 x + m11 y + m12)

struct UserError : std::runtime_error { using std::runtime_error::runtime_error; };
struct MemoryLimitError : UserError { using UserError::UserError; };

struct Options {
  std::string mapPath, macroDir, outputDir = "out";
  bool hasRoi = false;
  cv::Rect2d roi;                 // map pixel coordinates
  double scale = 1.0;             // output px per (median) macro px
  std::string outputMode = "auto";  // auto|single|tiles
  double maxMemoryMB = 4096;
  int tileSize = 1024;
  int tileMargin = 16;
  std::string model = "auto";     // auto|similarity|affine
  int workSize = 1600;            // long side used for feature detection
  int maxFeatures = 4000;
  double blendWidth = 16;         // output px, width of the soft transition at seams
  double hardSeamPx = 1.5;        // alignment RMS (output px) above which a hard seam is used
  bool experimentalGroupBridging = false;  // opt-in: place disconnected groups after validation (MM-014)
  bool verbose = false;
};

inline cv::Matx33d h3(const Aff& a) {
  return cv::Matx33d(a(0, 0), a(0, 1), a(0, 2), a(1, 0), a(1, 1), a(1, 2), 0, 0, 1);
}
inline Aff fromH(const cv::Matx33d& m) {
  return Aff(m(0, 0), m(0, 1), m(0, 2), m(1, 0), m(1, 1), m(1, 2));
}
inline Aff identity() { return Aff(1, 0, 0, 0, 1, 0); }
inline Aff mul(const Aff& a, const Aff& b) { return fromH(h3(a) * h3(b)); }  // apply b first
inline Aff inv(const Aff& a) { return fromH(h3(a).inv()); }
inline cv::Point2d apply(const Aff& a, const cv::Point2d& p) {
  return {a(0, 0) * p.x + a(0, 1) * p.y + a(0, 2), a(1, 0) * p.x + a(1, 1) * p.y + a(1, 2)};
}
inline double scaleOf(const Aff& a) { return std::sqrt(std::abs(a(0, 0) * a(1, 1) - a(0, 1) * a(1, 0))); }
inline double angleDeg(const Aff& a) {
  return std::atan2(a(1, 0) - a(0, 1), a(0, 0) + a(1, 1)) * 180.0 / CV_PI;
}
inline Aff scaling(double s) { return Aff(s, 0, 0, 0, s, 0); }
inline Aff translation(double tx, double ty) { return Aff(1, 0, tx, 0, 1, ty); }

inline std::vector<cv::Point2d> footprint(const Aff& T, int w, int h) {
  return {apply(T, {0, 0}), apply(T, {double(w - 1), 0}), apply(T, {double(w - 1), double(h - 1)}),
          apply(T, {0, double(h - 1)})};
}

// Closed-form least-squares similarity (rotation+uniform scale+translation) src->dst.
template <class P>
bool fitSimilarity(const std::vector<P>& src, const std::vector<P>& dst, const std::vector<char>* mask, Aff& out) {
  double sx = 0, sy = 0, dx = 0, dy = 0;
  int n = 0;
  for (size_t i = 0; i < src.size(); ++i) {
    if (mask && !(*mask)[i]) continue;
    sx += src[i].x; sy += src[i].y; dx += dst[i].x; dy += dst[i].y; ++n;
  }
  if (n < 2) return false;
  sx /= n; sy /= n; dx /= n; dy /= n;
  double na = 0, nb = 0, den = 0;
  for (size_t i = 0; i < src.size(); ++i) {
    if (mask && !(*mask)[i]) continue;
    double x = src[i].x - sx, y = src[i].y - sy, u = dst[i].x - dx, v = dst[i].y - dy;
    na += x * u + y * v; nb += x * v - y * u; den += x * x + y * y;
  }
  if (den < 1e-12) return false;
  double a = na / den, b = nb / den;
  out = Aff(a, -b, dx - (a * sx - b * sy), b, a, dy - (b * sx + a * sy));
  return std::isfinite(a) && std::isfinite(b);
}

}  // namespace pcb
