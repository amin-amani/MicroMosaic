// Feature extraction, map localisation and pairwise matching with validation.
#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <iostream>
#include <opencv2/calib3d.hpp>
#include <opencv2/features2d.hpp>
#include <opencv2/flann.hpp>
#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>
#include "core.hpp"

namespace fs = std::filesystem;
namespace pcb {

cv::Mat loadColor(const std::string& p) {
  cv::Mat m = cv::imread(p, cv::IMREAD_COLOR | cv::IMREAD_IGNORE_ORIENTATION);
  if (m.empty()) throw UserError("cannot read image: " + p);
  return m;
}

std::vector<std::string> listImages(const std::string& dir) {
  if (!fs::is_directory(dir)) throw UserError("macro directory does not exist: " + dir);
  std::vector<std::string> out;
  for (auto& e : fs::directory_iterator(dir)) {
    if (!e.is_regular_file()) continue;
    std::string ext = e.path().extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return std::tolower(c); });
    if (ext == ".jpg" || ext == ".jpeg" || ext == ".png" || ext == ".tif" || ext == ".tiff" || ext == ".bmp" || ext == ".webp")
      out.push_back(e.path().string());
  }
  std::sort(out.begin(), out.end());  // only for determinism; order carries no meaning
  return out;
}

static cv::Mat prepGray(const cv::Mat& bgr) {
  cv::Mat g, o;
  cv::cvtColor(bgr, g, cv::COLOR_BGR2GRAY);
  cv::createCLAHE(2.0, cv::Size(8, 8))->apply(g, o);
  return o;
}

static void detectSift(const cv::Mat& gray, int n, std::vector<cv::KeyPoint>& kps, cv::Mat& desc) {
  auto sift = cv::SIFT::create(n, 3, 0.02, 10, 1.6);
  sift->detectAndCompute(gray, cv::noArray(), kps, desc);
}

static void ratioMatches(const cv::Mat& q, const cv::Mat& t, float ratio, std::vector<cv::DMatch>& out) {
  out.clear();
  if (q.rows < 2 || t.rows < 2) return;
  cv::FlannBasedMatcher fm;
  std::vector<std::vector<cv::DMatch>> knn;
  fm.knnMatch(q, t, knn, 2);
  for (auto& k : knn)
    if (k.size() == 2 && k[0].distance < ratio * k[1].distance) out.push_back(k[0]);
}

static Aff matToAff(const cv::Mat& M) {
  return Aff(M.at<double>(0, 0), M.at<double>(0, 1), M.at<double>(0, 2), M.at<double>(1, 0), M.at<double>(1, 1),
             M.at<double>(1, 2));
}

SimFit ransacSimilarity(const std::vector<cv::Point2f>& src, const std::vector<cv::Point2f>& dst, double thr,
                        double rthr) {
  SimFit f;
  if (src.size() < 4) return f;
  std::vector<uchar> inl;
  cv::Mat M = cv::estimateAffinePartial2D(src, dst, inl, cv::RANSAC, thr, 4000, 0.999, 10);
  if (M.empty()) return f;
  Aff T = matToAff(M);
  std::vector<char> mask(src.size(), 0);
  double t = thr;
  for (int it = 0; it < 6; ++it) {
    int cnt = 0;
    for (size_t i = 0; i < src.size(); ++i) {
      cv::Point2d p = apply(T, {src[i].x, src[i].y});
      mask[i] = std::hypot(p.x - dst[i].x, p.y - dst[i].y) <= t;
      cnt += mask[i];
    }
    if (cnt < 3) return f;
    Aff T2;
    if (!fitSimilarity(src, dst, &mask, T2)) return f;
    T = T2;
    t = std::max(rthr, t * 0.6);
  }
  double se = 0;
  int n = 0;
  for (size_t i = 0; i < src.size(); ++i) {
    cv::Point2d p = apply(T, {src[i].x, src[i].y});
    double e = std::hypot(p.x - dst[i].x, p.y - dst[i].y);
    mask[i] = e <= rthr;
    if (mask[i]) { se += e * e; ++n; }
  }
  if (n < 3) return f;
  f.ok = true; f.T = T; f.inl = mask; f.n = n; f.rms = std::sqrt(se / n);
  return f;
}

static double hullArea(const std::vector<cv::Point2f>& pts, const std::vector<char>& mask) {
  std::vector<cv::Point2f> v;
  for (size_t i = 0; i < pts.size(); ++i) if (mask[i]) v.push_back(pts[i]);
  if (v.size() < 3) return 0;
  std::vector<cv::Point2f> h;
  cv::convexHull(v, h);
  return cv::contourArea(h);
}

static double polyArea(const std::vector<cv::Point2d>& p) {
  std::vector<cv::Point2f> f;
  for (auto& q : p) f.emplace_back(float(q.x), float(q.y));
  return std::abs(cv::contourArea(f));
}

MapData loadMap(const Options& o) {
  MapData m;
  m.path = o.mapPath;
  if (o.mapPath.empty()) throw UserError("--map is required");
  m.color = loadColor(o.mapPath);
  double ls = std::max(m.color.cols, m.color.rows);
  double ms = std::min(1.0, 3000.0 / ls);
  cv::Mat work;
  if (ms < 1) cv::resize(m.color, work, cv::Size(), ms, ms, cv::INTER_AREA); else work = m.color;
  detectSift(prepGray(work), 6000, m.kps, m.desc);
  for (auto& k : m.kps) { k.pt.x = float(k.pt.x / ms); k.pt.y = float(k.pt.y / ms); }
  if (m.kps.size() < 20) throw UserError("map image has too few features");
  return m;
}

static void localizeOnMap(MacroInfo& m, const cv::Mat& workGray, const MapData& map, const Options& o) {
  double workLong = std::max(workGray.cols, workGray.rows);
  int bestN = 0;
  std::string note = "no_candidate";
  std::vector<double> tried;
  for (double L : {1600.0, 1200.0, 800.0, 500.0, 300.0}) {
    double Lw = std::min(L, workLong);
    if (std::find(tried.begin(), tried.end(), Lw) != tried.end()) continue;
    tried.push_back(Lw);
    double f = Lw / workLong;
    cv::Mat g;
    if (f < 1) cv::resize(workGray, g, cv::Size(), f, f, cv::INTER_AREA); else g = workGray;
    std::vector<cv::KeyPoint> kp;
    cv::Mat d;
    detectSift(g, 2500, kp, d);
    if (kp.size() < 10) continue;
    double sTot = f * m.workScale;  // L px per original px
    std::vector<cv::DMatch> mt;
    ratioMatches(d, map.desc, 0.85f, mt);
    if (mt.size() < 10) { note = "few_matches"; continue; }
    std::vector<cv::Point2f> src, dst;
    for (auto& x : mt) {
      src.emplace_back(float(kp[x.queryIdx].pt.x / sTot), float(kp[x.queryIdx].pt.y / sTot));
      dst.push_back(map.kps[x.trainIdx].pt);
    }
    SimFit fit = ransacSimilarity(src, dst, 8.0, 4.0);
    if (!fit.ok) { note = "ransac_failed"; continue; }
    double ratio = double(fit.n) / mt.size();
    double sc = scaleOf(fit.T);
    auto fp = footprint(fit.T, m.width, m.height);
    cv::Point2d c(0, 0);
    for (auto& p : fp) { c.x += p.x / 4; c.y += p.y / 4; }
    double W = map.color.cols, H = map.color.rows;
    double spread = 0;
    {
      std::vector<cv::Point2f> pm;
      for (auto& p : dst) pm.push_back(p);
      spread = hullArea(pm, fit.inl) / std::max(1.0, polyArea(fp));
    }
    if (fit.n < 10) { note = "few_inliers"; continue; }
    if (ratio < 0.12) { note = "low_inlier_ratio"; continue; }
    if (sc < 0.003 || sc > 3) { note = "implausible_scale"; continue; }
    if (c.x < -0.1 * W || c.x > 1.1 * W || c.y < -0.1 * H || c.y > 1.1 * H) { note = "outside_map"; continue; }
    if (spread < 0.04) { note = "poor_spread"; continue; }
    if (fit.n > bestN) {
      bestN = fit.n; m.toMap = fit.T; m.mapInliers = fit.n; m.mapRms = fit.rms; note = "ok";
    }
  }
  m.mapLocalized = bestN > 0;
  m.mapNote = m.mapLocalized ? "ok" : note;
}

void analyzeMacro(MacroInfo& m, const MapData& map, const Options& o) {
  cv::Mat img = loadColor(m.path);
  m.width = img.cols; m.height = img.rows;
  double longSide = std::max(img.cols, img.rows);
  m.workScale = std::min(1.0, o.workSize / longSide);
  cv::Mat work;
  if (m.workScale < 1) cv::resize(img, work, cv::Size(), m.workScale, m.workScale, cv::INTER_AREA); else work = img;
  m.thumbScale = std::min(1.0, 480.0 / longSide);
  if (m.thumbScale < 1) cv::resize(img, m.thumb, cv::Size(), m.thumbScale, m.thumbScale, cv::INTER_AREA);
  else m.thumb = img.clone();
  img.release();
  cv::Mat gray = prepGray(work);
  detectSift(gray, o.maxFeatures, m.kps, m.desc);
  for (auto& k : m.kps) { k.pt.x = float(k.pt.x / m.workScale); k.pt.y = float(k.pt.y / m.workScale); }
  if (!map.desc.empty()) localizeOnMap(m, gray, map, o);
}

static std::string fmt(const char* f, double a = 0, double b = 0, double c = 0, double d = 0) {
  char buf[300];
  std::snprintf(buf, sizeof buf, f, a, b, c, d);
  return buf;
}

PairResult matchPair(const MacroInfo& A, const MacroInfo& B, int ia, int ib, const Options& o, PairDebug* dbg) {
  PairResult r;
  r.a = ia; r.b = ib;
  cv::theRNG().state = 0x9E3779B9u;  // deterministic, independent of processing order
  if (A.desc.empty() || B.desc.empty()) { r.reason = "no_features"; r.detail = "an image has no descriptors"; return r; }
  std::vector<cv::DMatch> fw, bw;
  ratioMatches(A.desc, B.desc, 0.8f, fw);
  ratioMatches(B.desc, A.desc, 0.8f, bw);
  r.rawFw = int(fw.size()); r.rawBw = int(bw.size());
  std::vector<int> back(B.desc.rows, -1);
  for (auto& m : bw) back[m.queryIdx] = m.trainIdx;
  std::vector<cv::Point2f> pa, pb;
  for (auto& m : fw)
    if (back[m.trainIdx] == m.queryIdx) { pa.push_back(A.kps[m.queryIdx].pt); pb.push_back(B.kps[m.trainIdx].pt); }
  r.matches = int(pa.size());
  if (dbg) { dbg->pa = pa; dbg->pb = pb; }
  if (r.matches < 15) { r.reason = "too_few_matches"; r.detail = fmt("mutual matches %.0f < 15", r.matches); return r; }

  double ws = std::min(A.workScale, B.workScale);
  r.workScale = ws;
  double thr = 4.0 / ws, rthr = 2.5 / ws;  // photos are slightly oblique: allow ~2.5 work-px residuals
  SimFit f = ransacSimilarity(pb, pa, thr, rthr);
  if (!f.ok) { r.reason = "ransac_failed"; r.detail = "RANSAC found no similarity with >= 3 inliers"; return r; }
  r.T_ab = f.T; r.inliers = f.n; r.rms = f.rms; r.inlierRatio = double(f.n) / r.matches;
  r.scale = scaleOf(f.T); r.rotDeg = angleDeg(f.T);
  r.hasModel = true;
  if (dbg) { dbg->inl = f.inl; dbg->hasModel = true; dbg->T = f.T; }

  // overlap geometry (computed up-front for diagnostics; assigned to the public fields at the original place)
  std::vector<cv::Point2f> pA = {{0, 0}, {float(A.width), 0}, {float(A.width), float(A.height)}, {0, float(A.height)}};
  std::vector<cv::Point2f> pB;
  for (auto& c : std::vector<cv::Point2d>{{0, 0}, {double(B.width), 0}, {double(B.width), double(B.height)}, {0, double(B.height)}}) {
    cv::Point2d q = apply(f.T, c);
    pB.emplace_back(float(q.x), float(q.y));
  }
  std::vector<cv::Point2f> inter;
  double ov = cv::intersectConvexConvex(pA, pB, inter, true);
  double minArea = std::min(cv::contourArea(pA), cv::contourArea(pB));
  double overlapFrac = ov / std::max(1.0, minArea);
  double spread = hullArea(pa, f.inl) / std::max(1.0, ov);
  r.dOverlap = overlapFrac; r.dSpread = spread;

  if (r.scale < 0.7 || r.scale > 1.43) { r.reason = "scale_out_of_range"; r.detail = fmt("scale %.3f outside [0.7, 1.43]", r.scale); return r; }
  if (std::abs(r.rotDeg) > 20) { r.reason = "rotation_out_of_range"; r.detail = fmt("|rotation| %.1f deg > 20", std::abs(r.rotDeg)); return r; }
  if (f.n < 15) { r.reason = "too_few_inliers"; r.detail = fmt("inliers %.0f < 15 (of %.0f mutual matches)", f.n, r.matches); return r; }
  if (r.inlierRatio < 0.2) { r.reason = "low_inlier_ratio"; r.detail = fmt("inlier ratio %.3f < 0.2 (%.0f of %.0f)", r.inlierRatio, f.n, r.matches); return r; }
  if (r.rms > 2.0 / ws) { r.reason = "high_reprojection_error"; r.detail = fmt("rms %.2f work px > 2.0", r.rms * ws); return r; }

  r.overlapFrac = overlapFrac;
  if (r.overlapFrac < 0.03) { r.reason = "overlap_too_small"; r.detail = fmt("overlap %.1f%% < 3%%", 100 * r.overlapFrac); return r; }
  r.spread = spread;
  bool spreadOk = r.spread >= 0.2 || (r.spread >= 0.06 && f.n >= 30);
  if (!spreadOk) {
    r.reason = "inliers_poorly_spread";
    r.detail = fmt("inlier hull covers %.1f%% of the overlap area; needs >= 20%% (or >= 6%% with >= 30 inliers; here %.0f inliers)", 100 * r.spread, f.n);
    return r;
  }

  // ambiguity test for repetitive patterns: a second, different consistent model
  std::vector<cv::Point2f> ra, rb;
  for (size_t i = 0; i < pa.size(); ++i) if (!f.inl[i]) { ra.push_back(pa[i]); rb.push_back(pb[i]); }
  if (ra.size() >= 15) {
    SimFit f2 = ransacSimilarity(rb, ra, thr, rthr);
    if (f2.ok) r.secondInliers = f2.n;
    if (f2.ok && f2.n >= std::max(15, int(0.75 * f.n)) && scaleOf(f2.T) > 0.7 && scaleOf(f2.T) < 1.43 &&
        std::abs(angleDeg(f2.T)) < 20) {
      cv::Point2d c1 = apply(f.T, {B.width / 2.0, B.height / 2.0}), c2 = apply(f2.T, {B.width / 2.0, B.height / 2.0});
      if (std::hypot(c1.x - c2.x, c1.y - c2.y) > 2.0 / ws) {
        r.reason = "ambiguous_repetitive_pattern";
        r.detail = fmt("a second, different model has %.0f inliers (>= max(15, 0.75*%.0f)); centres differ by %.0f px", f2.n, f.n, std::hypot(c1.x - c2.x, c1.y - c2.y));
        return r;
      }
    }
  }

  // subsample inliers for the global solver
  std::vector<int> ids;
  for (size_t i = 0; i < pa.size(); ++i) if (f.inl[i]) ids.push_back(int(i));
  size_t step = std::max<size_t>(1, ids.size() / 250);
  for (size_t i = 0; i < ids.size(); i += step) { r.ptsA.push_back(pa[ids[i]]); r.ptsB.push_back(pb[ids[i]]); }
  r.accepted = true;
  return r;
}

}  // namespace pcb
