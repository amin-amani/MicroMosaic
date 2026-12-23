// Public API of the library (also used by the tests).
#pragma once
#include <functional>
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

// ---------------------------------------------------------------------------------------------------------------------
// Experimental cross-group bridging (MM-014, opt-in). It changes placement only: pairs, groups and thresholds of the
// normal pipeline are untouched, and pixels still come from the original macro files.
struct BridgeDecision {
  int ga = -1, gb = -1;             // group ids (ga < gb)
  int movedGroup = -1;              // group (re)positioned by this bridge, -1 if none
  bool accepted = false;
  std::string reason;               // machine-readable code, "accepted" when accepted
  std::vector<std::pair<int, int>> supporters;                    // image pairs used for the transform
  std::vector<std::pair<std::pair<int, int>, std::string>> excluded;  // candidate pairs not used, with the reason
  std::vector<int> images;          // images of the moved group
  double fitRmsPx = -1;             // worst per-supporter RMS under the joint transform (mosaic px)
  int agreeBlocks = 0, disagreeBlocks = 0, ambiguousBlocks = 0;  // held-out image evidence
  std::string mapCheck = "unavailable";  // unavailable | weak_not_used | consistent | inconsistent
  double mapDisagreementPx = -1;    // mosaic px, -1 when there is no map evidence
};

struct BridgingResult {
  std::vector<BridgeDecision> decisions;
  int placedBefore = 0, placedAfter = 0;
};

// All mutual matches, inlier mask and model of a pair (a < b). The default re-runs matchPair; tests may inject their own.
using PairEvidenceFn = std::function<PairDebug(const Session&, int a, int b)>;

// Updates pl for validated bridges; on any failed validation the placement of that group stays as it was.
BridgingResult applyGroupBridging(const Session& s, Placement& pl, const Options& o, const PairEvidenceFn& evidence = PairEvidenceFn());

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
  BridgingResult bridging;   // filled only with Options::experimentalGroupBridging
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

// ---------------------------------------------------------------------------------------------------------------------
// Cross-group consensus diagnostics (MM-009). Observational only: it never accepts a pair, connects or merges groups,
// changes a threshold or touches the placement/rendering of the normal pipeline.
struct ConsensusOptions {
  // Diagnostic bins, as fractions of the reference length (median long side of the macros, i.e. mosaic px). They are
  // a-priori conventions for labelling, not acceptance thresholds, and must not be tuned to one dataset.
  double compatibleFrac = 0.03;   // two candidates agree on the relative group placement when they differ by at most this
  double contradictFrac = 0.10;   // ... and contradict each other above this; in between = "near"
  double mapFrac = 0.10;          // disagreement with the map-implied placement above this = "map_inconsistent"
  int minInliers = 8;             // candidates with fewer inliers are only counted, not compared
  int maxCandidatesPerGroupPair = 16;
};

struct ConsensusCandidate {
  int a = -1, b = -1;             // a belongs to the lower-numbered group, b to the higher one
  std::string reasonCode;         // why the pipeline rejected the pair
  int inliers = 0, secondInliers = -1;
  double inlierRatio = 0, spread = 0, overlap = 0, rotDeg = 0, scale = 1, rmsWork = 0;
  Aff H = identity();             // mosaic px of the higher group -> mosaic px of the lower group
  bool evidence = false;          // inlier keypoints could be retrieved (needed for the independence check)
  int evidenceCount = 0;
  bool mapAvailable = false;      // both groups have a map hypothesis
  double mapDisagreementPx = 0, mapDisagreementFrac = 0;
};

struct ConsensusComparison {
  int i = 0, j = 0;               // candidate indices
  double maxPx = 0, meanPx = 0;   // displacement of the higher group's probe points in the lower group's frame
  std::string klass;              // compatible | near | contradictory
  std::string independence;       // disjoint_images | shared_image_distinct_keypoints | shared_keypoints | unknown
  bool sharesImage = false;
  int sharedKeypoints = 0;
};

struct ConsensusCluster {
  std::vector<int> members;       // maximal sets of mutually compatible candidates
  std::vector<int> independentMembers;
  double maxInternalPx = 0;
};

struct GroupPairConsensus {
  int ga = -1, gb = -1;
  int crossGroupPairs = 0, notExamined = 0, noModel = 0, implausibleGeometry = 0, belowMinInliers = 0, acceptedAnomaly = 0, truncated = 0;
  std::vector<ConsensusCandidate> candidates;
  std::vector<ConsensusComparison> comparisons;
  std::vector<ConsensusCluster> clusters;   // best first
  std::string status;             // single_candidate | consensus_independent | consensus_dependent |
                                  // consensus_with_contradictions | contradictory | unresolved | no_eligible_candidates
  std::string repetitionRisk;     // elevated | indicators_present | none_detected (never "safe")
  std::vector<std::string> indicators;
  std::string mapCheck;           // unavailable | consistent | inconsistent | mixed
  std::string reviewPriority;     // triage label for a future task: high | medium | low (not a decision)
};

struct GroupConsensusReport {
  double referenceLength = 0;
  ConsensusOptions options;
  std::vector<GroupPairConsensus> groupPairs;   // every pair of groups joined by at least one cross-group pair
};

// Retrieves the RANSAC inlier keypoints (original px of image a and image b, a < b) of a pair. The default
// implementation re-runs matchPair for that pair (deterministic, diagnostic only); tests may inject their own.
using EvidenceFn = std::function<bool(const Session&, int a, int b, std::vector<cv::Point2f>& pa, std::vector<cv::Point2f>& pb)>;

GroupConsensusReport computeGroupConsensus(const Session& s, const ConsensusOptions& co = ConsensusOptions(), const EvidenceFn& evidence = EvidenceFn());
std::string groupConsensusJson(const Session& s, const GroupConsensusReport& r);

struct GroupConsensusResult { std::string jsonPath; GroupConsensusReport report; };
// Writes group_consensus.json (analysis only; no rendering). Failures throw std::runtime_error ("cannot ...").
GroupConsensusResult writeGroupConsensus(const Session& s, const std::string& outDir, const ConsensusOptions& co = ConsensusOptions());

Session analyze(const Options& o);                       // features, matching, global adjustment, map registration
RunResult produce(Session& s, const Options& o);        // placement, rendering, files, report
RunResult run(const Options& o);
cv::Mat assembleFromManifest(const std::string& manifestPath);

}  // namespace pcb
