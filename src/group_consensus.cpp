// Cross-group consensus diagnostics (MM-009). Read-only: it only reads the Session of analyze() and never changes a
// decision, threshold, group, placement or rendering. For every pair of alignment groups joined by rejected pairs it
// asks whether several rejected candidate models independently support the same relative placement.
#include <algorithm>
#include <bitset>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <stdexcept>
#include <system_error>
#include "json.hpp"
#include "pipeline.hpp"

namespace fs = std::filesystem;
namespace pcb {
namespace {

std::string codeOf(const std::string& reason) {
  auto p = reason.find(' ');
  return p == std::string::npos ? reason : reason.substr(0, p);
}

// Corners and centre of an image, in the mosaic frame of its group.
std::vector<cv::Point2d> probePoints(const Session& s, int img) {
  const auto& m = s.macros[img];
  std::vector<cv::Point2d> p = footprint(identity(), m.width, m.height);
  p.emplace_back((m.width - 1) / 2.0, (m.height - 1) / 2.0);
  for (auto& q : p) q = apply(s.align.G[img], q);
  return p;
}

// Displacement between two placements of the same probe points (max and mean, in mosaic px).
void displacement(const Aff& h1, const Aff& h2, const std::vector<cv::Point2d>& probes, double& maxPx, double& meanPx) {
  maxPx = 0; meanPx = 0;
  for (auto& q : probes) {
    cv::Point2d a = apply(h1, q), b = apply(h2, q);
    double d = std::hypot(a.x - b.x, a.y - b.y);
    maxPx = std::max(maxPx, d);
    meanPx += d;
  }
  if (!probes.empty()) meanPx /= double(probes.size());
}

struct Evidence {
  bool ok = false;
  int a = -1, b = -1;            // original pair order (a < b)
  std::vector<cv::Point2f> pa, pb;
  const std::vector<cv::Point2f>* of(int img) const { return img == a ? &pa : (img == b ? &pb : nullptr); }
};

bool defaultEvidence(const Session& s, int a, int b, std::vector<cv::Point2f>& pa, std::vector<cv::Point2f>& pb) {
  PairDebug dbg;
  PairResult r = matchPair(s.macros[a], s.macros[b], a, b, s.opts, &dbg);
  (void)r;
  if (!dbg.hasModel) return false;
  for (size_t k = 0; k < dbg.pa.size() && k < dbg.pb.size(); ++k)
    if (k < dbg.inl.size() && dbg.inl[k]) { pa.push_back(dbg.pa[k]); pb.push_back(dbg.pb[k]); }
  return !pa.empty();
}

struct MapHyp {
  bool ok = false;
  Aff H = identity();            // group mosaic px -> map px
  std::string strength = "none";
};

MapHyp mapHypothesis(const Session& s, int c) {
  MapHyp h;
  if (c < int(s.compMap.size()) && s.compMap[c].localized) {
    h.ok = true; h.H = s.compMap[c].H; h.strength = "placed_by_pipeline";
    return h;
  }
  int best = -1;
  for (int i : s.align.comps[c])
    if (s.macros[i].mapLocalized && (best < 0 || s.macros[i].mapInliers > s.macros[best].mapInliers)) best = i;
  if (best >= 0) {  // a direct map match exists but the pipeline did not trust it enough to place the group
    h.ok = true; h.H = mul(s.macros[best].toMap, inv(s.align.G[best])); h.strength = "unplaced_direct_match";
  }
  return h;
}

// Portable C++17 population count (no compiler builtins).
int countBits(uint32_t v) { return static_cast<int>(std::bitset<32>(v).count()); }

// Bron-Kerbosch with pivoting on bitmasks (at most 16 candidates per group pair).
void bronKerbosch(uint32_t R, uint32_t P, uint32_t X, const std::vector<uint32_t>& adj, std::vector<uint32_t>& out) {
  if (!P && !X) { out.push_back(R); return; }
  int pivot = -1, bestCnt = -1;
  for (int u = 0; u < int(adj.size()); ++u)
    if (((P | X) >> u) & 1u) {
      int c = countBits(P & adj[u]);
      if (c > bestCnt) { bestCnt = c; pivot = u; }
    }
  uint32_t cand = P & ~(pivot >= 0 ? adj[pivot] : 0u);
  for (int v = 0; v < int(adj.size()); ++v)
    if ((cand >> v) & 1u) {
      bronKerbosch(R | (1u << v), P & adj[v], X & adj[v], adj, out);
      P &= ~(1u << v);
      X |= (1u << v);
    }
}

std::vector<int> bitsOf(uint32_t m) {
  std::vector<int> v;
  for (int i = 0; i < 32; ++i) if ((m >> i) & 1u) v.push_back(i);
  return v;
}

bool finite(double v) { return std::isfinite(v); }

void writeTextChecked(const std::string& path, const std::string& text) {  // same contract as diagnostics.cpp
  std::ofstream f(path, std::ios::binary | std::ios::trunc);
  if (!f) throw std::runtime_error("cannot open " + path + " for writing");
  f << text;
  f.flush();
  f.close();
  if (f.fail()) {
    std::error_code ec;
    fs::remove(path, ec);
    throw std::runtime_error("cannot write " + path);
  }
}

}  // namespace

GroupConsensusReport computeGroupConsensus(const Session& s, const ConsensusOptions& co, const EvidenceFn& evidenceFn) {
  const int n = int(s.macros.size());
  if (n == 0 || int(s.align.compOf.size()) != n || int(s.align.G.size()) != n)
    throw std::runtime_error("group consensus: session has no alignment groups");
  EvidenceFn getEvidence = evidenceFn ? evidenceFn : EvidenceFn(defaultEvidence);

  GroupConsensusReport rep;
  rep.options = co;
  {
    std::vector<double> ls;
    for (auto& m : s.macros) ls.push_back(std::max(m.width, m.height));
    std::sort(ls.begin(), ls.end());
    rep.referenceLength = ls[ls.size() / 2];
  }
  const double ref = rep.referenceLength;

  std::map<std::pair<int, int>, const PairResult*> examined;
  for (auto& p : s.pairs) examined[{std::min(p.a, p.b), std::max(p.a, p.b)}] = &p;

  std::map<std::pair<int, int>, GroupPairConsensus> gp;
  for (int i = 0; i < n; ++i)
    for (int j = i + 1; j < n; ++j) {
      int gi = s.align.compOf[i], gj = s.align.compOf[j];
      if (gi == gj) continue;
      std::pair<int, int> key{std::min(gi, gj), std::max(gi, gj)};
      GroupPairConsensus& g = gp[key];
      g.ga = key.first; g.gb = key.second;
      g.crossGroupPairs++;
      auto it = examined.find({i, j});
      if (it == examined.end()) { g.notExamined++; continue; }
      const PairResult& p = *it->second;
      if (p.accepted) { g.acceptedAnomaly++; continue; }   // cannot happen: accepted edges define the groups
      if (!p.hasModel) { g.noModel++; continue; }
      std::string code = codeOf(p.reason);
      if (code == "scale_out_of_range" || code == "rotation_out_of_range") { g.implausibleGeometry++; continue; }
      if (p.inliers < co.minInliers) { g.belowMinInliers++; continue; }
      ConsensusCandidate c;
      int a = p.a, b = p.b;
      Aff T = p.T_ab;                                   // maps pixels of b into pixels of a
      if (s.align.compOf[a] != key.first) { std::swap(a, b); T = inv(p.T_ab); }
      c.a = a; c.b = b;
      c.reasonCode = code; c.inliers = p.inliers; c.secondInliers = p.secondInliers;
      c.inlierRatio = p.inlierRatio; c.spread = p.dSpread; c.overlap = p.dOverlap;
      c.rotDeg = p.rotDeg; c.scale = p.scale; c.rmsWork = p.rms * p.workScale;
      c.H = mul(s.align.G[a], mul(T, inv(s.align.G[b])));   // higher group's mosaic px -> lower group's mosaic px
      g.candidates.push_back(c);
    }

  for (auto& kv : gp) {
    GroupPairConsensus& g = kv.second;
    auto& C = g.candidates;
    std::sort(C.begin(), C.end(), [](const ConsensusCandidate& x, const ConsensusCandidate& y) {
      if (x.inliers != y.inliers) return x.inliers > y.inliers;
      return std::make_pair(x.a, x.b) < std::make_pair(y.a, y.b);
    });
    const int cap = std::clamp(co.maxCandidatesPerGroupPair, 0, 31);   // candidate sets are 32-bit masks (1u << index)
    if (int(C.size()) > cap) { g.truncated = int(C.size()) - cap; C.resize(cap); }
    const int m = int(C.size());
    if (m == 0) { g.status = "no_eligible_candidates"; g.repetitionRisk = "none_detected"; g.mapCheck = "unavailable"; g.reviewPriority = "low"; continue; }

    // ---- evidence (inlier keypoints) for the independence check
    std::vector<Evidence> ev(m);
    for (int i = 0; i < m; ++i) {
      int a = std::min(C[i].a, C[i].b), b = std::max(C[i].a, C[i].b);
      ev[i].a = a; ev[i].b = b;
      try { ev[i].ok = getEvidence(s, a, b, ev[i].pa, ev[i].pb) && !ev[i].pa.empty() && ev[i].pa.size() == ev[i].pb.size(); }
      catch (const std::exception&) { ev[i].ok = false; }
      if (!ev[i].ok) { ev[i].pa.clear(); ev[i].pb.clear(); }
      C[i].evidence = ev[i].ok; C[i].evidenceCount = int(ev[i].pa.size());
    }

    // ---- map hypotheses (informational cross-check, MM-008)
    MapHyp ha = mapHypothesis(s, g.ga), hb = mapHypothesis(s, g.gb);
    for (int i = 0; i < m; ++i) {
      if (!ha.ok || !hb.ok) continue;
      Aff pred = mul(inv(ha.H), hb.H);                      // higher group's mosaic px -> lower group's mosaic px, via the map
      double mx, mean;
      displacement(C[i].H, pred, probePoints(s, C[i].b), mx, mean);
      C[i].mapAvailable = true; C[i].mapDisagreementPx = mx; C[i].mapDisagreementFrac = mx / ref;
    }

    // ---- pairwise comparison of the relative placements
    std::vector<uint32_t> compat(m, 0), dep(m, 0);
    for (int i = 0; i < m; ++i)
      for (int j = i + 1; j < m; ++j) {
        ConsensusComparison cmp;
        cmp.i = i; cmp.j = j;
        std::vector<cv::Point2d> probes = probePoints(s, C[i].b);
        for (auto& q : probePoints(s, C[j].b)) probes.push_back(q);
        displacement(C[i].H, C[j].H, probes, cmp.maxPx, cmp.meanPx);
        cmp.klass = cmp.maxPx <= co.compatibleFrac * ref ? "compatible" : (cmp.maxPx > co.contradictFrac * ref ? "contradictory" : "near");
        // independence of the supporting observations
        std::vector<int> shared;
        for (int x : {C[i].a, C[i].b}) if (x == C[j].a || x == C[j].b) shared.push_back(x);
        cmp.sharesImage = !shared.empty();
        if (!ev[i].ok || !ev[j].ok) cmp.independence = "unknown";
        else {
          for (int x : shared) {
            const auto* pi = ev[i].of(x); const auto* pj = ev[j].of(x);
            if (!pi || !pj) continue;
            for (auto& u : *pi)
              for (auto& v : *pj)
                if ((u.x - v.x) * (u.x - v.x) + (u.y - v.y) * (u.y - v.y) < 1.0f) { cmp.sharedKeypoints++; break; }
          }
          cmp.independence = cmp.sharedKeypoints > 0 ? "shared_keypoints" : (cmp.sharesImage ? "shared_image_distinct_keypoints" : "disjoint_images");
        }
        if (cmp.klass == "compatible") { compat[i] |= 1u << j; compat[j] |= 1u << i; }
        if (cmp.independence == "shared_keypoints" || cmp.independence == "unknown") { dep[i] |= 1u << j; dep[j] |= 1u << i; }
        g.comparisons.push_back(cmp);
      }
    auto cmpOf = [&](int i, int j) -> const ConsensusComparison& {
      if (i > j) std::swap(i, j);
      for (auto& c : g.comparisons) if (c.i == i && c.j == j) return c;
      throw std::logic_error("missing comparison");
    };

    // ---- clusters = maximal sets of mutually compatible candidates; independent subset = no shared evidence
    std::vector<uint32_t> cliques;
    bronKerbosch(0, m >= 32 ? 0xffffffffu : ((1u << m) - 1u), 0, compat, cliques);
    std::vector<ConsensusCluster> cl;
    std::vector<int> indepCount;
    for (uint32_t mask : cliques) {
      ConsensusCluster c;
      c.members = bitsOf(mask);
      const int k = int(c.members.size());
      int bestCnt = 0; uint32_t bestSub = 0;
      for (uint32_t sub = 1; sub < (1u << k); ++sub) {
        int cnt = countBits(sub);
        if (cnt <= bestCnt) continue;
        bool ok = true;
        for (int x = 0; x < k && ok; ++x)
          if ((sub >> x) & 1u)
            for (int y = x + 1; y < k; ++y)
              if (((sub >> y) & 1u) && ((dep[c.members[x]] >> c.members[y]) & 1u)) { ok = false; break; }
        if (ok) { bestCnt = cnt; bestSub = sub; }
      }
      for (int x = 0; x < k; ++x) if ((bestSub >> x) & 1u) c.independentMembers.push_back(c.members[x]);
      for (size_t x = 0; x < c.members.size(); ++x)
        for (size_t y = x + 1; y < c.members.size(); ++y) c.maxInternalPx = std::max(c.maxInternalPx, cmpOf(c.members[x], c.members[y]).maxPx);
      cl.push_back(c);
    }
    auto totalInl = [&](const ConsensusCluster& c) { int t = 0; for (int i : c.members) t += C[i].inliers; return t; };
    std::sort(cl.begin(), cl.end(), [&](const ConsensusCluster& x, const ConsensusCluster& y) {
      if (x.independentMembers.size() != y.independentMembers.size()) return x.independentMembers.size() > y.independentMembers.size();
      if (x.members.size() != y.members.size()) return x.members.size() > y.members.size();
      if (totalInl(x) != totalInl(y)) return totalInl(x) > totalInl(y);
      return x.members < y.members;
    });
    g.clusters = cl;
    const ConsensusCluster& L = g.clusters.front();
    std::vector<char> inL(m, 0);
    for (int i : L.members) inL[i] = 1;
    bool contra = false, anyContra = false;
    for (auto& c : g.comparisons) {
      if (c.klass == "contradictory") anyContra = true;
      if (c.klass == "contradictory" && (inL[c.i] != inL[c.j])) contra = true;   // an outsider contradicts the best cluster
    }
    if (m == 1) g.status = "single_candidate";
    else if (L.members.size() >= 2 && L.independentMembers.size() >= 2) g.status = contra ? "consensus_with_contradictions" : "consensus_independent";
    else if (L.members.size() >= 2) g.status = anyContra ? "contradictory" : "consensus_dependent";
    else g.status = anyContra ? "contradictory" : "unresolved";

    // ---- repetitive-pattern indicators (informational; "none_detected" is not a guarantee)
    std::vector<int> focus = L.members.size() >= 2 ? L.members : std::vector<int>();
    if (focus.empty()) for (int i = 0; i < m; ++i) focus.push_back(i);
    if (anyContra) g.indicators.push_back("rival_hypotheses: candidates contradict each other");
    bool narrow = false, second = false;
    for (int i : focus) {
      if (C[i].spread < 0.2) narrow = true;
      if (C[i].secondInliers >= 0 && C[i].secondInliers >= 0.5 * C[i].inliers) second = true;
    }
    if (second) g.indicators.push_back("second_model: an alternative model with at least half of the inliers exists");
    if (narrow) g.indicators.push_back("narrow_inlier_cluster: inlier spread below 0.2 (clustered evidence)");
    bool dependent = false, unknownEv = false;
    for (auto& c : g.comparisons) {
      if (c.independence == "shared_keypoints") dependent = true;
      if (c.independence == "unknown") unknownEv = true;
    }
    if (dependent) g.indicators.push_back("shared_keypoints: some candidates reuse the same inlier keypoints");
    if (unknownEv) g.indicators.push_back("evidence_unavailable: independence could not be checked for some candidates");
    g.repetitionRisk = (anyContra || second) ? "elevated" : ((narrow || dependent || unknownEv) ? "indicators_present" : "none_detected");

    // ---- map check
    int mc = 0, mi = 0, mn = 0;
    for (int i : focus) {
      if (!C[i].mapAvailable) { mn++; continue; }
      (C[i].mapDisagreementFrac <= co.mapFrac ? mc : mi)++;
    }
    g.mapCheck = (mc + mi == 0) ? "unavailable" : (mi == 0 ? "consistent" : (mc == 0 ? "inconsistent" : "mixed"));
    (void)mn;

    // ---- triage label for a future task (not a decision)
    if (g.status == "consensus_independent" && g.mapCheck != "inconsistent" && g.repetitionRisk != "elevated") g.reviewPriority = "high";
    else if (g.status == "consensus_independent" || g.status == "consensus_dependent" || g.status == "consensus_with_contradictions") g.reviewPriority = "medium";
    else g.reviewPriority = "low";
  }

  for (auto& kv : gp) rep.groupPairs.push_back(kv.second);
  return rep;
}

std::string groupConsensusJson(const Session& s, const GroupConsensusReport& r) {
  JsonWriter j;
  const auto& M = s.macros;
  j.beginObject();
  j.kv("note", "Diagnostics only. No pair was accepted, no group was connected or merged, no threshold or decision changed. "
               "Labels are triage hints for a future task, not decisions. 'none_detected' repetition risk is not a guarantee.");
  j.key("parameters").beginObject();
  j.kv("reference_length_px", r.referenceLength).kv("compatible_fraction", r.options.compatibleFrac).kv("contradiction_fraction", r.options.contradictFrac)
      .kv("map_fraction", r.options.mapFrac).kv("min_inliers", r.options.minInliers).kv("max_candidates_per_group_pair", r.options.maxCandidatesPerGroupPair)
      .kv("shared_keypoint_tolerance_px", 1.0);
  j.endObject();

  std::map<std::string, int> byStatus;
  int withCandidates = 0;
  for (auto& g : r.groupPairs) { byStatus[g.status]++; if (!g.candidates.empty()) withCandidates++; }
  j.key("summary").beginObject();
  j.kv("images", int(M.size())).kv("groups", int(s.align.comps.size())).kv("group_pairs_with_cross_group_pairs", int(r.groupPairs.size()))
      .kv("group_pairs_with_eligible_candidates", withCandidates);
  j.key("by_status").beginObject();
  for (auto& kv : byStatus) j.kv(kv.first, kv.second);
  j.endObject();
  j.endObject();

  j.key("groups").beginArray();
  for (size_t c = 0; c < s.align.comps.size(); ++c) {
    MapHyp h = mapHypothesis(s, int(c));
    j.beginObject().kv("id", int(c)).kv("size", int(s.align.comps[c].size()));
    j.key("images").beginArray();
    for (int i : s.align.comps[c]) j.beginObject().kv("index", i).kv("name", M[i].name).endObject();
    j.endArray();
    j.kv("placed_by_pipeline", c < s.compMap.size() && s.compMap[c].localized).kv("map_hypothesis", h.strength);
    j.endObject();
  }
  j.endArray();

  j.key("group_pairs").beginArray();
  for (auto& g : r.groupPairs) {
    j.beginObject();
    j.kv("group_a", g.ga).kv("group_b", g.gb).kv("status", g.status).kv("review_priority", g.reviewPriority)
        .kv("repetition_risk", g.repetitionRisk).kv("map_check", g.mapCheck);
    j.key("indicators").beginArray();
    for (auto& t : g.indicators) j.value(t);
    j.endArray();
    j.key("counts").beginObject();
    j.kv("cross_group_pairs", g.crossGroupPairs).kv("eligible_candidates", int(g.candidates.size())).kv("not_examined", g.notExamined)
        .kv("no_model", g.noModel).kv("implausible_geometry", g.implausibleGeometry).kv("below_min_inliers", g.belowMinInliers)
        .kv("truncated", g.truncated).kv("accepted_cross_group_anomaly", g.acceptedAnomaly);
    j.endObject();
    j.key("candidates").beginArray();
    for (size_t i = 0; i < g.candidates.size(); ++i) {
      const auto& c = g.candidates[i];
      j.beginObject().kv("id", int(i)).kv("image_a", c.a).kv("image_b", c.b).kv("name_a", M[c.a].name).kv("name_b", M[c.b].name)
          .kv("reason_code", c.reasonCode).kv("inliers", c.inliers).kv("inlier_ratio", c.inlierRatio).kv("inlier_spread", c.spread)
          .kv("overlap_percent", 100 * c.overlap).kv("rotation_deg", c.rotDeg).kv("scale", c.scale).kv("rms_px_work", c.rmsWork);
      j.opt("second_model_inliers", c.secondInliers >= 0, c.secondInliers);
      bool fin = finite(c.H(0, 0)) && finite(c.H(0, 2)) && finite(c.H(1, 2));
      j.key("implied_group_transform").beginObject();
      j.opt("rotation_deg", fin, angleDeg(c.H)).opt("scale", fin, scaleOf(c.H)).opt("tx", fin, c.H(0, 2)).opt("ty", fin, c.H(1, 2));
      j.endObject();
      j.kv("evidence_available", c.evidence).kv("evidence_inliers", c.evidenceCount);
      j.opt("map_disagreement_px", c.mapAvailable && finite(c.mapDisagreementPx), c.mapDisagreementPx);
      j.opt("map_disagreement_fraction", c.mapAvailable && finite(c.mapDisagreementFrac), c.mapDisagreementFrac);
      j.endObject();
    }
    j.endArray();
    j.key("comparisons").beginArray();
    for (auto& c : g.comparisons)
      j.beginObject().kv("candidate_i", c.i).kv("candidate_j", c.j).kv("max_displacement_px", c.maxPx).kv("mean_displacement_px", c.meanPx)
          .kv("fraction_of_reference", c.maxPx / r.referenceLength).kv("class", c.klass).kv("independence", c.independence)
          .kv("shares_image", c.sharesImage).kv("shared_keypoints", c.sharedKeypoints).endObject();
    j.endArray();
    j.key("clusters").beginArray();
    for (auto& c : g.clusters) {
      j.beginObject();
      j.key("members").beginArray(); for (int x : c.members) j.value(x); j.endArray();
      j.key("independent_members").beginArray(); for (int x : c.independentMembers) j.value(x); j.endArray();
      j.kv("independent_support", int(c.independentMembers.size())).kv("max_internal_displacement_px", c.maxInternalPx);
      j.endObject();
    }
    j.endArray();
    j.endObject();
  }
  j.endArray();
  j.endObject();
  return j.str();
}

GroupConsensusResult writeGroupConsensus(const Session& s, const std::string& outDir, const ConsensusOptions& co) {
  GroupConsensusResult R;
  {
    std::error_code ec;
    fs::create_directories(outDir, ec);
    if (ec || !fs::is_directory(outDir))
      throw std::runtime_error("cannot create output directory " + outDir + (ec ? ": " + ec.message() : ""));
  }
  R.report = computeGroupConsensus(s, co);
  R.jsonPath = (fs::path(outDir) / "group_consensus.json").string();
  writeTextChecked(R.jsonPath, groupConsensusJson(s, R.report));
  return R;
}

}  // namespace pcb
