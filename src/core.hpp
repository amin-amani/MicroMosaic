// Internal data structures and stage interfaces.
#pragma once
#include <opencv2/core.hpp>
#include <opencv2/features2d.hpp>
#include <atomic>
#include <string>
#include <vector>
#include "common.hpp"

namespace pcb {

struct MacroInfo {
  std::string path, name;
  int width = 0, height = 0;
  double workScale = 1;  // work px per original px
  cv::Mat thumb;         // colour thumbnail (exposure statistics only)
  double thumbScale = 1;
  std::vector<cv::KeyPoint> kps;  // coordinates in ORIGINAL pixels
  cv::Mat desc;
  bool mapLocalized = false;      // direct macro->map match found
  Aff toMap = identity();         // original macro px -> map px
  int mapInliers = 0;
  double mapRms = 0;
  std::string mapNote;
};

struct MapData {
  std::string path;
  cv::Mat color;
  std::vector<cv::KeyPoint> kps;  // map pixel coordinates
  cv::Mat desc;
};

struct PairResult {
  int a = -1, b = -1;       // T_ab maps pixels of b into pixels of a
  bool accepted = false;
  std::string reason;       // why rejected ("" if accepted)
  int matches = 0, inliers = 0;
  double inlierRatio = 0, rms = 0, spread = 0, overlapFrac = 0, rotDeg = 0, scale = 1;
  Aff T_ab = identity();
  std::vector<cv::Point2f> ptsA, ptsB;  // subsampled inliers (original px)
  double alignRms = -1;     // residual after global adjustment (mosaic px)
  std::string loopStatus;   // loop_verified | bridge_unverified | ""
  // --- diagnostics only (never used for decisions) ---
  int rawFw = 0, rawBw = 0;      // ratio-test matches a->b and b->a before the mutual check
  bool hasModel = false;         // RANSAC produced a similarity model
  double dOverlap = 0, dSpread = 0;  // overlap fraction / inlier spread, computed whenever hasModel
  int secondInliers = -1;        // inliers of the 2nd model in the ambiguity test (-1 = test not run)
  double workScale = 1;          // min work scale of the two images (rms * workScale = rms in work px)
  std::string detail;            // exact numbers behind the rejection reason
};

// Optional raw data of one pair for diagnostic images.
struct PairDebug {
  std::vector<cv::Point2f> pa, pb;  // mutual matches (original px of a / b)
  std::vector<char> inl;            // RANSAC inlier mask (empty if no model)
  bool hasModel = false;
  Aff T = identity();
};

struct SimFit {
  bool ok = false;
  Aff T = identity();
  std::vector<char> inl;
  int n = 0;
  double rms = 0;
};

// analysis.cpp
cv::Mat loadColor(const std::string& path);  // ignores EXIF orientation (same pixels for analysis and render)
std::vector<std::string> listImages(const std::string& dir);
MapData loadMap(const Options& o);
void analyzeMacro(MacroInfo& m, const MapData& map, const Options& o);
SimFit ransacSimilarity(const std::vector<cv::Point2f>& src, const std::vector<cv::Point2f>& dst, double thr, double refineThr);
PairResult matchPair(const MacroInfo& A, const MacroInfo& B, int ia, int ib, const Options& o, PairDebug* dbg = nullptr);

// align.cpp
struct AlignResult {
  int n = 0;
  std::vector<int> compOf;
  std::vector<std::vector<int>> comps;
  std::vector<Aff> G;  // macro px -> normalised mosaic px of its component (median scale = 1)
  std::string model = "similarity";
  double rmsSim = 0, rmsAff = 0;
  std::string modelNote;
};
AlignResult globalAlign(const std::vector<MacroInfo>& macros, std::vector<PairResult>& pairs, const Options& o);

struct CompPlacement {
  bool localized = false;
  Aff H = identity();  // mosaic px -> map px
  int support = 0;
  std::string note;
};
std::vector<CompPlacement> registerToMap(const std::vector<MacroInfo>& macros, const AlignResult& al);

struct Placement {
  bool mapValid = false;
  double k = 1;  // output (canvas) px per map px
  std::vector<Aff> T;              // macro px -> canvas px
  std::vector<char> placed;
  std::vector<std::string> note;
  std::vector<cv::Rect> bbox;
  cv::Rect canvas;
};
cv::Rect bboxOf(const Aff& T, int w, int h);  // integer canvas bounding box of a placed macro
Placement buildPlacement(const std::vector<MacroInfo>& macros, const AlignResult& al,
                         const std::vector<CompPlacement>& cp, const Options& o);

// render.cpp
struct HardSeam { int a, b; std::string reason; cv::Rect rect; };

struct RenderCtx {
  const std::vector<MacroInfo>* macros = nullptr;
  int n = 0;
  std::vector<int> idx;  // placed images
  std::vector<Aff> T, Tinv;
  std::vector<cv::Rect> bbox;
  std::vector<double> sEff;
  std::vector<cv::Vec3d> gain;
  std::vector<uint8_t> hard;  // n*n
  double blendWidth = 16;
};

std::vector<cv::Vec3d> computeGains(const std::vector<MacroInfo>& macros, const Placement& pl);
std::vector<HardSeam> computeHardSeams(const std::vector<MacroInfo>& macros, const Placement& pl,
                                       const std::vector<PairResult>& pairs, const AlignResult& al,
                                       const Options& o, std::vector<uint8_t>& hardMatrix);
RenderCtx makeRenderCtx(const std::vector<MacroInfo>& macros, const Placement& pl,
                        const std::vector<cv::Vec3d>& gains, const std::vector<uint8_t>& hard, const Options& o);
cv::Mat renderRegion(const RenderCtx& c, cv::Rect region, int margin);  // CV_8UC4 BGRA
extern std::atomic<long> g_renderCalls;

struct OutputPlan {
  std::string mode, reason;
  double estSingleMB = 0, estTileMB = 0;
};
OutputPlan planOutput(const Options& o, long long w, long long h, double largestSrcBytes, double baseBytes);

}  // namespace pcb
