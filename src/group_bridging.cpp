// Experimental cross-group bridging (MM-014). Opt-in; only the Placement is changed.
//
// A bridge between two alignment groups is accepted only if all of the following hold:
//  1. MM-009 reports consensus_independent (compatible candidates, nothing contradicts them);
//  2. at least two supporters use four different photos, one of them with >= 15 inliers;
//  3. no supporter has a competing second model (checked for every candidate, because the pipeline's own test
//     is never reached by pairs rejected for spread or inlier count);
//  4. one joint similarity fits every supporter;
//  5. image content away from the supporting keypoints agrees with the result and is not periodic;
//  6. reliable map evidence (both groups placed by the pipeline) does not contradict it.
// Every failure leaves the placement of the group as it was. The constants are conservative conventions.
#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <opencv2/imgproc.hpp>
#include "pipeline.hpp"

namespace pcb {
namespace {

constexpr int kStrongInliers = 15;     // the pipeline's own inlier floor
constexpr int kRivalMinInliers = 8;    // a second model with >= max(8, half of the first) makes a candidate ambiguous
constexpr double kRivalShiftWork = 8;  // ... if it moves the image centre by more than this (work px)
constexpr double kFitRmsFrac = 0.01;   // per-supporter RMS under the joint transform, fraction of the reference length
constexpr int kBlock = 32, kNear = 6, kFar = 48, kKeypointRadius = 16;  // held-out check, work px
constexpr double kBlockNcc = 0.6, kRivalPeak = 0.05;
constexpr int kMinAgree = 8, kPairMinDecided = 12;
constexpr double kMinAgreeFrac = 0.5, kPairMinFrac = 0.25;

using ImagePair = std::pair<int, int>;

struct Blocks { int agree = 0, disagree = 0, ambiguous = 0; };

bool plausible(const Aff& T) {
  double s = scaleOf(T);
  return std::isfinite(s) && s > 0.7 && s < 1.43 && std::abs(angleDeg(T)) < 20;
}

bool hasRivalModel(const Session& s, int a, int b, const PairDebug& d) {
  std::vector<cv::Point2f> ra, rb;
  int first = 0;
  for (size_t i = 0; i < d.pa.size(); ++i) {
    if (d.inl[i]) ++first;
    else { ra.push_back(d.pa[i]); rb.push_back(d.pb[i]); }
  }
  const int need = std::max(kRivalMinInliers, (first + 1) / 2);
  if (int(ra.size()) < need) return false;
  const double ws = std::min(s.macros[a].workScale, s.macros[b].workScale);
  cv::theRNG().state = 0x9E3779B9u;
  SimFit f = ransacSimilarity(rb, ra, 4.0 / ws, 2.5 / ws);
  if (!f.ok || f.n < need || !plausible(f.T)) return false;
  cv::Point2d c(s.macros[b].width / 2.0, s.macros[b].height / 2.0), p = apply(d.T, c), q = apply(f.T, c);
  return std::hypot(p.x - q.x, p.y - q.y) > kRivalShiftWork / ws;
}

class GrayCache {  // work-resolution grey copies of the ORIGINAL macros, used for validation only
 public:
  explicit GrayCache(const Session& s) : s_(s) {}
  const cv::Mat& get(int i) {
    auto it = m_.find(i);
    if (it != m_.end()) return it->second;
    cv::Mat img = loadColor(s_.macros[i].path), g;
    if (img.cols != s_.macros[i].width || img.rows != s_.macros[i].height) throw UserError("image changed on disk: " + s_.macros[i].path);
    cv::cvtColor(img, g, cv::COLOR_BGR2GRAY);
    const double f = s_.macros[i].workScale;
    if (f < 1) cv::resize(g, g, cv::Size(), f, f, cv::INTER_AREA);
    cv::GaussianBlur(g, g, cv::Size(), 1.0);
    return m_.emplace(i, g).first->second;
  }
 private:
  const Session& s_;
  std::map<int, cv::Mat> m_;
};

bool textured(const cv::Mat& t) {  // enough contrast in two directions (a straight edge alone does not localise)
  cv::Scalar mean, sd;
  cv::meanStdDev(t, mean, sd);
  if (sd[0] < 10) return false;
  cv::Mat gx, gy;
  cv::Sobel(t, gx, CV_32F, 1, 0);
  cv::Sobel(t, gy, CV_32F, 0, 1);
  const double a = gx.dot(gx), b = gx.dot(gy), c = gy.dot(gy);
  const double mid = (a + c) / 2, d = std::sqrt((a - c) * (a - c) / 4 + b * b);
  return mid + d > 0 && (mid - d) / (mid + d) > 0.1;
}

// Compares image j (moved group) with image i (already placed) under the proposed canvas transforms. Each textured
// block of j is searched around its predicted position in i: it agrees if the peak is at the prediction and unique,
// is ambiguous if an equally good peak exists elsewhere (periodic content), and disagrees otherwise.
Blocks compareHeldOut(const Session& s, GrayCache& cache, int i, int j, const Aff& Ti, const Aff& Tj,
                      const std::vector<cv::Point2d>& keypointsCanvas) {
  Blocks out;
  const cv::Mat &A = cache.get(i), &B = cache.get(j);
  const double fi = s.macros[i].workScale, fj = s.macros[j].workScale;
  const Aff canvasToI = mul(scaling(fi), inv(Ti));
  const Aff M = mul(canvasToI, mul(Tj, scaling(1.0 / fj)));  // work px of j -> work px of i
  cv::Mat warped, valid;
  cv::warpAffine(B, warped, cv::Mat(M), A.size(), cv::INTER_LINEAR, cv::BORDER_CONSTANT);
  cv::warpAffine(cv::Mat(B.size(), CV_8U, cv::Scalar(255)), valid, cv::Mat(M), A.size(), cv::INTER_NEAREST, cv::BORDER_CONSTANT);
  cv::Mat keypoints = cv::Mat::zeros(A.size(), CV_8U);
  for (auto& p : keypointsCanvas) {
    cv::Point2d q = apply(canvasToI, p);
    if (q.x > -kKeypointRadius && q.y > -kKeypointRadius && q.x < A.cols + kKeypointRadius && q.y < A.rows + kKeypointRadius)
      cv::circle(keypoints, cv::Point(int(q.x), int(q.y)), kKeypointRadius, cv::Scalar(255), -1);
  }
  for (int y = kNear; y + kBlock + kNear <= A.rows; y += kBlock)
    for (int x = kNear; x + kBlock + kNear <= A.cols; x += kBlock) {
      const cv::Rect blk(x, y, kBlock, kBlock);
      if (cv::countNonZero(valid(blk)) != blk.area() || cv::countNonZero(keypoints(blk)) != 0) continue;
      const cv::Mat t = warped(blk);
      if (!textured(t)) continue;
      const cv::Rect win = cv::Rect(x - kFar, y - kFar, kBlock + 2 * kFar, kBlock + 2 * kFar) & cv::Rect(0, 0, A.cols, A.rows);
      cv::Mat R;
      cv::matchTemplate(A(win), t, R, cv::TM_CCOEFF_NORMED);
      cv::patchNaNs(R, -1);
      const cv::Rect near = cv::Rect(x - win.x - kNear, y - win.y - kNear, 2 * kNear + 1, 2 * kNear + 1) & cv::Rect(0, 0, R.cols, R.rows);
      double peak = -1, rival = -1;
      cv::minMaxLoc(R(near), nullptr, &peak);
      if (peak < kBlockNcc) { out.disagree++; continue; }
      R(near).setTo(-1);
      cv::minMaxLoc(R, nullptr, &rival);
      if (rival >= peak - kRivalPeak) out.ambiguous++;
      else out.agree++;
    }
  return out;
}

struct Proposal {
  size_t decision;
  int moved;
  Aff F;  // moved group's mosaic px -> canvas px
};

}  // namespace

BridgingResult applyGroupBridging(const Session& s, Placement& pl, const Options&, const PairEvidenceFn& evidenceFn) {
  BridgingResult res;
  const int n = int(s.macros.size());
  for (char p : pl.placed) res.placedBefore += p ? 1 : 0;
  res.placedAfter = res.placedBefore;
  if (s.align.comps.size() < 2) return res;

  std::map<ImagePair, PairDebug> cache;
  auto evidence = [&](int a, int b) -> const PairDebug& {
    auto it = cache.find({a, b});
    if (it != cache.end()) return it->second;
    PairDebug d;
    if (evidenceFn) d = evidenceFn(s, a, b);
    else matchPair(s.macros[a], s.macros[b], a, b, s.opts, &d);
    if (d.pa.size() != d.pb.size() || d.inl.size() != d.pa.size()) d = PairDebug();
    return cache.emplace(ImagePair{a, b}, d).first->second;
  };
  EvidenceFn inliersOnly = [&](const Session&, int a, int b, std::vector<cv::Point2f>& pa, std::vector<cv::Point2f>& pb) {
    const PairDebug& d = evidence(a, b);
    for (size_t k = 0; d.hasModel && k < d.pa.size(); ++k)
      if (d.inl[k]) { pa.push_back(d.pa[k]); pb.push_back(d.pb[k]); }
    return !pa.empty();
  };
  const GroupConsensusReport rep = computeGroupConsensus(s, ConsensusOptions(), inliersOnly);
  const double ref = rep.referenceLength;

  // Canvas frame of each placed group: T[i] = F * G[i].
  const int groups = int(s.align.comps.size());
  std::vector<char> placedGroup(groups, 0), locked(groups, 0);
  std::vector<Aff> F(groups, identity());
  for (int c = 0; c < groups; ++c) {
    const int i = s.align.comps[c][0];
    if (pl.placed[i]) { placedGroup[c] = 1; F[c] = mul(pl.T[i], inv(s.align.G[i])); }
  }

  // ---- checks 1-4: joint group transform from the supporting candidates
  std::map<size_t, Aff> joint;                        // decision index -> H (gb mosaic -> ga mosaic)
  std::map<size_t, const GroupPairConsensus*> source;
  for (const auto& g : rep.groupPairs) {
    if (g.candidates.empty()) continue;
    BridgeDecision d;
    d.ga = g.ga; d.gb = g.gb;
    const size_t id = res.decisions.size();
    auto reject = [&](const std::string& why) { d.reason = why; res.decisions.push_back(d); };
    if (g.status != "consensus_independent") { reject("no_independent_consensus: " + g.status); continue; }

    std::vector<int> usable;
    bool rivalSeen = false;
    for (int m : g.clusters.front().members) {
      const ConsensusCandidate& c = g.candidates[m];
      const int a = std::min(c.a, c.b), b = std::max(c.a, c.b);
      std::string why;
      if (c.reasonCode != "inliers_poorly_spread" && c.reasonCode != "too_few_inliers" && c.reasonCode != "low_inlier_ratio")
        why = c.reasonCode;
      else if (!c.evidence) why = "evidence_unavailable";
      else if (hasRivalModel(s, a, b, evidence(a, b))) { why = "competing_second_model"; rivalSeen = true; }
      if (why.empty()) usable.push_back(m);
      else d.excluded.push_back({{a, b}, why});
    }
    // two usable candidates on four different photos, at least one of them strong
    std::set<int> support;
    for (size_t x = 0; x < usable.size(); ++x)
      for (size_t y = x + 1; y < usable.size(); ++y) {
        const ConsensusCandidate &p = g.candidates[usable[x]], &q = g.candidates[usable[y]];
        if (p.a != q.a && p.b != q.b && std::max(p.inliers, q.inliers) >= kStrongInliers) { support.insert(usable[x]); support.insert(usable[y]); }
      }
    if (support.empty()) { reject(rivalSeen ? "repetitive_or_competing_model" : "insufficient_independent_support"); continue; }

    // Equal weight per supporter: each contributes the same number of correspondences.
    std::vector<std::vector<cv::Point2d>> from(support.size()), to(support.size());
    std::vector<cv::Point2d> allFrom, allTo;
    size_t k = 0;
    for (int m : support) {
      const ConsensusCandidate& c = g.candidates[m];
      const int a = std::min(c.a, c.b), b = std::max(c.a, c.b);
      d.supporters.push_back({a, b});
      const PairDebug& e = evidence(a, b);
      for (size_t q = 0; q < e.pa.size(); ++q) {
        if (!e.inl[q]) continue;
        cv::Point2d pa = e.pa[q], pb = e.pb[q];
        if (c.a != a) std::swap(pa, pb);   // now pa lies in c.a (group ga), pb in c.b (group gb)
        to[k].push_back(apply(s.align.G[c.a], pa));
        from[k].push_back(apply(s.align.G[c.b], pb));
      }
      for (size_t q = 0; q < 120; ++q) { allFrom.push_back(from[k][q % from[k].size()]); allTo.push_back(to[k][q % to[k].size()]); }
      ++k;
    }
    Aff H;
    if (!fitSimilarity(allFrom, allTo, nullptr, H) || !plausible(H)) { reject("implausible_group_transform"); continue; }
    for (k = 0; k < from.size(); ++k) {
      double se = 0;
      for (size_t q = 0; q < from[k].size(); ++q) {
        cv::Point2d p = apply(H, from[k][q]) - to[k][q];
        se += p.dot(p);
      }
      d.fitRmsPx = std::max(d.fitRmsPx, std::sqrt(se / from[k].size()));
    }
    if (d.fitRmsPx > kFitRmsFrac * ref) { reject("supporters_do_not_fit_one_transform"); continue; }
    joint[id] = H;
    source[id] = &g;
    res.decisions.push_back(d);
  }

  // ---- checks 5-6 and integration
  GrayCache gray(s);
  // Returns false (and sets the reason) if the proposed frame of `moved` is not confirmed.
  auto validate = [&](BridgeDecision& d, int moved, const Aff& Fm) {
    std::vector<cv::Point2d> kps;
    for (auto& sp : d.supporters) {
      const PairDebug& e = evidence(sp.first, sp.second);
      for (size_t q = 0; q < e.pa.size(); ++q) {
        if (!e.inl[q]) continue;
        for (auto& ip : {std::make_pair(sp.first, e.pa[q]), std::make_pair(sp.second, e.pb[q])}) {
          const int c = s.align.compOf[ip.first];
          kps.push_back(apply(mul(c == moved ? Fm : F[c], s.align.G[ip.first]), ip.second));
        }
      }
    }
    d.agreeBlocks = d.disagreeBlocks = d.ambiguousBlocks = 0;
    bool badPair = false;
    for (int j : s.align.comps[moved]) {
      const Aff Tj = mul(Fm, s.align.G[j]);
      const cv::Rect bj = bboxOf(Tj, s.macros[j].width, s.macros[j].height);
      for (int i = 0; i < n; ++i) {
        const int c = s.align.compOf[i];
        if (c == moved || !placedGroup[c]) continue;
        const Aff Ti = mul(F[c], s.align.G[i]);
        if ((bboxOf(Ti, s.macros[i].width, s.macros[i].height) & bj).area() <= 0) continue;
        const Blocks b = compareHeldOut(s, gray, i, j, Ti, Tj, kps);
        d.agreeBlocks += b.agree; d.disagreeBlocks += b.disagree; d.ambiguousBlocks += b.ambiguous;
        if (b.agree + b.disagree >= kPairMinDecided && b.agree < kPairMinFrac * (b.agree + b.disagree)) badPair = true;
      }
    }
    const int decided = d.agreeBlocks + d.disagreeBlocks;
    if (badPair || (decided >= kMinAgree && d.agreeBlocks < kMinAgreeFrac * decided)) { d.reason = "held_out_content_disagrees"; return false; }
    if (d.agreeBlocks < kMinAgree) {
      d.reason = d.ambiguousBlocks > d.agreeBlocks ? "held_out_content_repetitive" : "insufficient_held_out_content";
      return false;
    }
    return true;
  };
  auto displacement = [&](int group, const Aff& F1, const Aff& F2) {  // canvas px
    double worst = 0;
    for (int i : s.align.comps[group]) {
      auto p = footprint(s.align.G[i], s.macros[i].width, s.macros[i].height);
      for (auto& q : p) {
        cv::Point2d v = apply(F1, q) - apply(F2, q);
        worst = std::max(worst, std::hypot(v.x, v.y));
      }
    }
    return worst;
  };
  auto commit = [&](BridgeDecision& d, int moved, const Aff& Fm) {
    F[moved] = Fm;
    placedGroup[moved] = 1;
    locked[moved] = 1;
    d.accepted = true; d.reason = "accepted"; d.movedGroup = moved; d.images = s.align.comps[moved];
    for (int i : s.align.comps[moved]) {
      pl.T[i] = mul(Fm, s.align.G[i]);
      pl.placed[i] = 1;
      pl.note[i] = "placed by experimental group bridge";
    }
  };

  // Map status of a bridge whose groups are not both placed by the pipeline: informational only.
  for (auto& kv : joint) {
    BridgeDecision& d = res.decisions[kv.first];
    double worst = -1;
    for (const auto& c : source[kv.first]->candidates)
      if (c.mapAvailable) worst = worst < 0 ? c.mapDisagreementPx : std::min(worst, c.mapDisagreementPx);
    if (worst >= 0) { d.mapCheck = "weak_not_used"; d.mapDisagreementPx = worst; }
  }

  // (a) both groups already placed via the map: the map is a reliable consistency check; realign the smaller group.
  const std::vector<char> byPipeline = placedGroup;
  for (auto& kv : joint) {
    BridgeDecision& d = res.decisions[kv.first];
    if (!byPipeline[d.ga] || !byPipeline[d.gb]) continue;
    const bool moveB = s.align.comps[d.gb].size() <= s.align.comps[d.ga].size();
    const int moved = moveB ? d.gb : d.ga, anchor = moveB ? d.ga : d.gb;
    if (locked[moved]) { d.reason = "group_already_repositioned"; continue; }
    const Aff Fm = mul(F[anchor], moveB ? kv.second : inv(kv.second));
    d.mapDisagreementPx = displacement(moved, F[moved], Fm) / scaleOf(F[anchor]);
    d.mapCheck = d.mapDisagreementPx <= ConsensusOptions().mapFrac * ref ? "consistent" : "inconsistent";
    if (d.mapCheck == "inconsistent") { d.reason = "contradicts_reliable_map"; continue; }
    if (validate(d, moved, Fm)) { commit(d, moved, Fm); locked[anchor] = 1; }
  }

  // (b) attach unplaced groups to placed ones until nothing changes. One group per round, so that every later bridge
  // is validated against everything placed before it.
  for (bool changed = true; changed;) {
    changed = false;
    std::map<int, std::vector<Proposal>> proposals;
    for (auto& kv : joint) {
      BridgeDecision& d = res.decisions[kv.first];
      if (d.accepted || !d.reason.empty() || placedGroup[d.ga] == placedGroup[d.gb]) continue;
      const bool moveB = placedGroup[d.ga];
      const int moved = moveB ? d.gb : d.ga, anchor = moveB ? d.ga : d.gb;
      const Aff Fm = mul(F[anchor], moveB ? kv.second : inv(kv.second));
      if (validate(d, moved, Fm)) proposals[moved].push_back({kv.first, moved, Fm});
    }
    for (auto& kv : proposals) {
      auto& v = kv.second;
      const double limit = ConsensusOptions().compatibleFrac * ref * scaleOf(v[0].F);
      bool conflict = false;
      for (size_t a = 0; a < v.size(); ++a)
        for (size_t b = a + 1; b < v.size(); ++b) conflict = conflict || displacement(kv.first, v[a].F, v[b].F) > limit;
      if (conflict) {
        for (auto& p : v) res.decisions[p.decision].reason = "conflicting_bridges_for_group";
        continue;
      }
      size_t best = 0;
      for (size_t a = 1; a < v.size(); ++a)
        if (res.decisions[v[a].decision].agreeBlocks > res.decisions[v[best].decision].agreeBlocks) best = a;
      for (size_t a = 0; a < v.size(); ++a)
        if (a != best) res.decisions[v[a].decision].reason = "redundant_with_accepted_bridge";
      commit(res.decisions[v[best].decision], kv.first, v[best].F);
      changed = true;
      break;
    }
  }
  for (auto& d : res.decisions)
    if (!d.accepted && d.reason.empty())
      d.reason = placedGroup[d.ga] && placedGroup[d.gb] ? "redundant_with_accepted_bridge" : "no_placed_anchor_group";

  // ---- bounding boxes and canvas of the final placement
  bool any = false;
  res.placedAfter = 0;
  for (int i = 0; i < n; ++i) {
    if (!pl.placed[i]) continue;
    res.placedAfter++;
    pl.bbox[i] = bboxOf(pl.T[i], s.macros[i].width, s.macros[i].height);
    pl.canvas = any ? (pl.canvas | pl.bbox[i]) : pl.bbox[i];
    any = true;
  }
  return res;
}

}  // namespace pcb
