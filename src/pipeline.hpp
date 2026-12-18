// Public API of the library (also used by the tests).
#pragma once
#include "core.hpp"

namespace pcb {

struct SkippedPair { int a, b; double centreDistance, limit; };  // pairs not matched because of the map prefilter

struct Session {
  Options opts;
  MapData map;
  std::vector<MacroInfo> macros;
  std::vector<PairResult> pairs;
  size_t pairsSkippedByMap = 0;
  std::vector<SkippedPair> skipped;
  AlignResult align;
  std::vector<CompPlacement> compMap;
  double baseBytes = 0, largestSrcBytes = 0;
  std::vector<std::string> warnings;
};

struct RunResult {
  std::string mode, modeReason;
  int width = 0, height = 0;
  cv::Rect region;           // output region in canvas coordinates
  double scale = 1;          // output px per median macro px
  double coveragePercent = 0;
  bool mapValid = false;
  double k = 1;              // output px per map px
  std::vector<std::string> names;
  std::vector<Aff> T;        // macro px -> output px
  std::vector<char> placed;
  std::vector<std::string> files;
  std::string reportPath, manifestPath, diagnosticPath;
  double estimatedMB = 0;
  // map coordinates of an output pixel (valid only if mapValid)
  cv::Point2d outToMap(cv::Point2d p) const {
    return {(p.x + region.x) / k, (p.y + region.y) / k};
  }
};

struct DiagnosticsResult {
  std::string jsonPath, matrixPath, contactPath;
  std::vector<std::string> correspondencePaths;
  std::vector<std::pair<std::string, int>> reasonCounts;  // status/reason code -> number of pairs
};
// Writes pair_diagnostics.json, pair_matrix.png, contact_sheet.jpg and correspondence images (analysis only, no rendering).
DiagnosticsResult writePairDiagnostics(const Session& s, const std::string& outDir);

Session analyze(const Options& o);                       // features, matching, global adjustment, map registration
RunResult produce(Session& s, const Options& o);        // placement, rendering, files, report
RunResult run(const Options& o);
cv::Mat assembleFromManifest(const std::string& manifestPath);

}  // namespace pcb
