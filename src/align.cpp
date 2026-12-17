// Global adjustment over the overlap graph, loop-consistency pruning, map registration and placement.
#include <algorithm>
#include <functional>
#include <map>
#include <numeric>
#include <queue>
#include <opencv2/imgproc.hpp>
#include "core.hpp"

namespace pcb {
namespace {

inline int paramCount(bool aff) { return aff ? 6 : 4; }
inline void coeffs(bool aff, double x, double y, double* rx, double* ry) {
  if (aff) {  // params: m00 m01 m02 m10 m11 m12
    double a[6] = {x, y, 1, 0, 0, 0}, b[6] = {0, 0, 0, x, y, 1};
    std::copy(a, a + 6, rx); std::copy(b, b + 6, ry);
  } else {    // params: a b tx ty ;  x' = a x - b y + tx ; y' = b x + a y + ty
    double a[4] = {x, -y, 1, 0}, b[4] = {y, x, 0, 1};
    std::copy(a, a + 4, rx); std::copy(b, b + 4, ry);
  }
}
inline Aff toAff(bool aff, const double* p) {
  return aff ? Aff(p[0], p[1], p[2], p[3], p[4], p[5]) : Aff(p[0], -p[1], p[2], p[1], p[0], p[3]);
}
inline void knownParams(bool aff, double* p) {
  if (aff) { double k[6] = {1, 0, 0, 0, 1, 0}; std::copy(k, k + 6, p); }
  else { double k[4] = {1, 0, 0, 0}; std::copy(k, k + 4, p); }
}

void solveComponent(const std::vector<int>& imgs, const std::vector<const PairResult*>& edges, bool aff,
                    std::vector<Aff>& G) {
  if (imgs.size() == 1) { G[imgs[0]] = identity(); return; }
  const int k = paramCount(aff);
  std::map<int, int> li;
  for (size_t i = 0; i < imgs.size(); ++i) li[imgs[i]] = int(i);
  std::vector<int> deg(imgs.size(), 0);
  for (auto e : edges) { deg[li[e->a]]++; deg[li[e->b]]++; }
  int anchor = int(std::max_element(deg.begin(), deg.end()) - deg.begin());
  std::vector<int> off(imgs.size(), -1);
  int nu = 0;
  for (size_t i = 0; i < imgs.size(); ++i) if (int(i) != anchor) { off[i] = nu; nu += k; }
  cv::Mat N = cv::Mat::zeros(nu, nu, CV_64F), bv = cv::Mat::zeros(nu, 1, CV_64F);
  double known[6];
  knownParams(aff, known);
  for (auto e : edges) {
    int ia = li[e->a], ib = li[e->b];
    double ww = 1.0 / double(e->ptsA.size());
    for (size_t q = 0; q < e->ptsA.size(); ++q) {
      double ax[6], ay[6], bx[6], by[6];
      coeffs(aff, e->ptsA[q].x, e->ptsA[q].y, ax, ay);
      coeffs(aff, e->ptsB[q].x, e->ptsB[q].y, bx, by);
      for (int axis = 0; axis < 2; ++axis) {
        const double* ca = axis == 0 ? ax : ay;
        const double* cb = axis == 0 ? bx : by;
        int idx[12]; double val[12]; int m = 0; double rhs = 0;
        if (off[ia] >= 0) for (int j = 0; j < k; ++j) { idx[m] = off[ia] + j; val[m++] = ca[j]; }
        else for (int j = 0; j < k; ++j) rhs -= ca[j] * known[j];
        if (off[ib] >= 0) for (int j = 0; j < k; ++j) { idx[m] = off[ib] + j; val[m++] = -cb[j]; }
        else for (int j = 0; j < k; ++j) rhs += cb[j] * known[j];
        for (int u = 0; u < m; ++u) {
          bv.at<double>(idx[u]) += ww * val[u] * rhs;
          for (int v = 0; v < m; ++v) N.at<double>(idx[u], idx[v]) += ww * val[u] * val[v];
        }
      }
    }
  }
  for (int i = 0; i < nu; ++i) N.at<double>(i, i) += 1e-9;
  cv::Mat x;
  if (!cv::solve(N, bv, x, cv::DECOMP_CHOLESKY)) cv::solve(N, bv, x, cv::DECOMP_SVD);
  for (size_t i = 0; i < imgs.size(); ++i) {
    if (int(i) == anchor) { G[imgs[i]] = identity(); continue; }
    double p[6];
    for (int j = 0; j < k; ++j) p[j] = x.at<double>(off[i] + j);
    G[imgs[i]] = toAff(aff, p);
  }
}

struct Graph {
  std::vector<std::vector<int>> comps;
  std::vector<int> compOf;
};

Graph components(int n, const std::vector<PairResult*>& act) {
  std::vector<int> p(n);
  std::iota(p.begin(), p.end(), 0);
  std::function<int(int)> find = [&](int x) { return p[x] == x ? x : p[x] = find(p[x]); };
  for (auto e : act) p[find(e->a)] = find(e->b);
  Graph g;
  g.compOf.assign(n, -1);
  std::map<int, int> id;
  for (int i = 0; i < n; ++i) {
    int r = find(i);
    if (!id.count(r)) { id[r] = int(g.comps.size()); g.comps.emplace_back(); }
    g.compOf[i] = id[r];
    g.comps[id[r]].push_back(i);
  }
  return g;
}

void solveAll(int n, const std::vector<PairResult*>& act, bool aff, std::vector<Aff>& G, Graph& g) {
  g = components(n, act);
  G.assign(n, identity());
  std::vector<std::vector<const PairResult*>> ce(g.comps.size());
  for (auto e : act) ce[g.compOf[e->a]].push_back(e);
  for (size_t c = 0; c < g.comps.size(); ++c) solveComponent(g.comps[c], ce[c], aff, G);
}

double edgeRms(const PairResult& e, const std::vector<Aff>& G) {
  double s = 0;
  for (size_t q = 0; q < e.ptsA.size(); ++q) {
    cv::Point2d a = apply(G[e.a], {e.ptsA[q].x, e.ptsA[q].y}), b = apply(G[e.b], {e.ptsB[q].x, e.ptsB[q].y});
    s += (a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y);
  }
  return std::sqrt(s / std::max<size_t>(1, e.ptsA.size()));
}

double rmsAll(const std::vector<PairResult*>& act, const std::vector<Aff>& G) {
  double s = 0; size_t n = 0;
  for (auto e : act) {
    for (size_t q = 0; q < e->ptsA.size(); ++q) {
      cv::Point2d a = apply(G[e->a], {e->ptsA[q].x, e->ptsA[q].y}), b = apply(G[e->b], {e->ptsB[q].x, e->ptsB[q].y});
      s += (a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y); ++n;
    }
  }
  return n ? std::sqrt(s / n) : 0;
}

bool connectedWithout(int n, const std::vector<PairResult*>& act, const PairResult* skip) {
  std::vector<std::vector<int>> adj(n);
  for (auto e : act) if (e != skip) { adj[e->a].push_back(e->b); adj[e->b].push_back(e->a); }
  std::vector<char> seen(n, 0);
  std::queue<int> q; q.push(skip->a); seen[skip->a] = 1;
  while (!q.empty()) { int u = q.front(); q.pop(); for (int v : adj[u]) if (!seen[v]) { seen[v] = 1; q.push(v); } }
  return seen[skip->b];
}

bool affineSane(const std::vector<Aff>& G, const Graph& g) {
  for (auto& comp : g.comps) {
    if (comp.size() < 2) continue;
    std::vector<double> sc;
    for (int i : comp) sc.push_back(scaleOf(G[i]));
    std::sort(sc.begin(), sc.end());
    double med = sc[sc.size() / 2];
    for (int i : comp) {
      cv::Matx22d L(G[i](0, 0), G[i](0, 1), G[i](1, 0), G[i](1, 1));
      cv::Mat w;
      cv::SVD::compute(cv::Mat(L), w);
      double s1 = w.at<double>(0), s2 = w.at<double>(1);
      double det = L(0, 0) * L(1, 1) - L(0, 1) * L(1, 0);
      if (det <= 0 || s2 <= 0 || s1 / s2 > 1.05 || scaleOf(G[i]) < 0.7 * med || scaleOf(G[i]) > 1.4 * med) return false;
    }
  }
  return true;
}

}  // namespace

AlignResult globalAlign(const std::vector<MacroInfo>& macros, std::vector<PairResult>& pairs, const Options& o) {
  const int n = int(macros.size());
  AlignResult R;
  R.n = n;
  auto active = [&] { std::vector<PairResult*> v; for (auto& p : pairs) if (p.accepted) v.push_back(&p); return v; };
  std::vector<Aff> G;
  Graph g;
  // --- loop-consistency pruning (similarity model) ---
  for (int iter = 0; iter < int(pairs.size()) + 1; ++iter) {
    auto act = active();
    solveAll(n, act, false, G, g);
    std::vector<double> res;
    for (auto e : act) { e->alignRms = edgeRms(*e, G); res.push_back(e->alignRms); }
    if (res.empty()) break;
    std::vector<double> sorted = res;
    std::sort(sorted.begin(), sorted.end());
    double med = sorted[sorted.size() / 2];
    double tol = std::max(4.0, 4.0 * med);
    PairResult* worst = nullptr;
    for (auto e : act)
      if (e->alignRms > tol && (!worst || e->alignRms > worst->alignRms) && connectedWithout(n, act, e)) worst = e;
    if (!worst) break;
    worst->accepted = false;
    worst->reason = "loop_inconsistent (alignment residual " + std::to_string(worst->alignRms) + " px)";
  }
  auto act = active();
  for (auto e : act) e->loopStatus = connectedWithout(n, act, e) ? "loop_verified" : "bridge_unverified";

  // --- model selection: similarity vs affine ---
  std::vector<Aff> Gs = G;
  Graph gs = g;
  R.rmsSim = rmsAll(act, Gs);
  R.model = "similarity";
  R.modelNote = "similarity is the default model";
  if (o.model != "similarity" && !act.empty()) {
    std::vector<Aff> Ga;
    Graph ga;
    solveAll(n, act, true, Ga, ga);
    R.rmsAff = rmsAll(act, Ga);
    size_t pts = 0; bool spreadOk = true;
    for (auto e : act) { pts += e->ptsA.size(); if (e->spread < 0.3 || e->inliers < 60) spreadOk = false; }
    bool sane = affineSane(Ga, ga);
    bool better = R.rmsAff < 0.7 * R.rmsSim && R.rmsSim > 0.7;
    char buf[200];
    std::snprintf(buf, sizeof buf, "rms similarity %.3f px, affine %.3f px, data_sufficient=%d, sane=%d", R.rmsSim, R.rmsAff,
                  int(spreadOk && pts >= 400), int(sane));
    if (o.model == "affine" && sane) { G = Ga; R.model = "affine"; R.modelNote = std::string("forced affine; ") + buf; }
    else if (o.model == "auto" && spreadOk && pts >= 400 && sane && better) { G = Ga; R.model = "affine"; R.modelNote = std::string("affine accepted; ") + buf; }
    else { G = Gs; R.modelNote = std::string("kept similarity; ") + buf; }
  }

  // --- normalise per-component scale so that the median macro has scale 1 ---
  Graph gf;
  gf = components(n, act);
  R.comps = gf.comps; R.compOf = gf.compOf;
  for (auto& comp : R.comps) {
    std::vector<double> sc;
    for (int i : comp) sc.push_back(scaleOf(G[i]));
    std::sort(sc.begin(), sc.end());
    double med = sc[sc.size() / 2];
    for (int i : comp) G[i] = mul(scaling(1.0 / med), G[i]);
  }
  R.G = G;
  for (auto e : act) e->alignRms = edgeRms(*e, G);
  return R;
}

// ---------------------------------------------------------------------------------------------

static std::vector<cv::Point2d> fivePts(const Aff& T, int w, int h) {
  auto f = footprint(T, w, h);
  f.push_back(apply(T, {(w - 1) / 2.0, (h - 1) / 2.0}));
  return f;
}

std::vector<CompPlacement> registerToMap(const std::vector<MacroInfo>& macros, const AlignResult& al) {
  std::vector<CompPlacement> out(al.comps.size());
  for (size_t c = 0; c < al.comps.size(); ++c) {
    auto& cp = out[c];
    std::vector<int> loc;
    for (int i : al.comps[c]) if (macros[i].mapLocalized) loc.push_back(i);
    if (loc.empty()) { cp.note = "no image of this group could be matched to the map"; continue; }
    auto fitFor = [&](const std::vector<int>& set, Aff& H) {
      std::vector<cv::Point2d> P, Q;
      for (int i : set) {
        auto p = fivePts(al.G[i], macros[i].width, macros[i].height);
        auto q = fivePts(macros[i].toMap, macros[i].width, macros[i].height);
        P.insert(P.end(), p.begin(), p.end()); Q.insert(Q.end(), q.begin(), q.end());
      }
      return fitSimilarity(P, Q, nullptr, H);
    };
    std::vector<Aff> Hi(loc.size());
    std::vector<char> okH(loc.size(), 0);
    for (size_t a = 0; a < loc.size(); ++a) okH[a] = fitFor({loc[a]}, Hi[a]);
    int bestSup = -1; long bestIn = -1; std::vector<int> bestSet;
    for (size_t k = 0; k < loc.size(); ++k) {
      if (!okH[k]) continue;
      std::vector<int> sup;
      long inl = 0;
      for (size_t i = 0; i < loc.size(); ++i) {
        if (!okH[i]) continue;
        const MacroInfo& m = macros[loc[i]];
        cv::Point2d cm = {(m.width - 1) / 2.0, (m.height - 1) / 2.0};
        cv::Point2d pred = apply(Hi[k], apply(al.G[loc[i]], cm)), obs = apply(m.toMap, cm);
        double area = 0;
        { auto fp = footprint(m.toMap, m.width, m.height); std::vector<cv::Point2f> f; for (auto& q : fp) f.emplace_back(float(q.x), float(q.y)); area = std::abs(cv::contourArea(f)); }
        double tol = 0.3 * std::sqrt(area);
        double dang = std::abs(angleDeg(Hi[k]) - angleDeg(Hi[i]));
        dang = std::min(dang, 360 - dang);
        double rs = scaleOf(Hi[k]) / scaleOf(Hi[i]);
        if (std::hypot(pred.x - obs.x, pred.y - obs.y) < tol && dang < 12 && rs > 1 / 1.2 && rs < 1.2) {
          sup.push_back(loc[i]); inl += m.mapInliers;
        }
      }
      if (int(sup.size()) > bestSup || (int(sup.size()) == bestSup && inl > bestIn)) { bestSup = int(sup.size()); bestIn = inl; bestSet = sup; }
    }
    if (bestSet.empty()) { cp.note = "map matches inconsistent"; continue; }
    Aff H;
    if (!fitFor(bestSet, H)) { cp.note = "map fit failed"; continue; }
    int maxIn = 0;
    for (int i : bestSet) maxIn = std::max(maxIn, macros[i].mapInliers);
    cp.support = int(bestSet.size());
    if (cp.support >= 2 || (cp.support == 1 && maxIn >= 30)) {
      cp.localized = true; cp.H = H;
      cp.note = std::to_string(cp.support) + " of " + std::to_string(loc.size()) + " map-matched images agree" +
                (cp.support == 1 ? " (single strong match)" : "");
    } else {
      cp.note = "only one weak map match (" + std::to_string(maxIn) + " inliers): not reliable";
    }
  }
  return out;
}

static cv::Rect bboxOf(const Aff& T, int w, int h) {
  auto f = footprint(T, w, h);
  double x0 = 1e300, y0 = 1e300, x1 = -1e300, y1 = -1e300;
  for (auto& p : f) { x0 = std::min(x0, p.x); y0 = std::min(y0, p.y); x1 = std::max(x1, p.x); y1 = std::max(y1, p.y); }
  int ix0 = int(std::floor(x0)), iy0 = int(std::floor(y0));
  return cv::Rect(ix0, iy0, int(std::ceil(x1)) + 1 - ix0, int(std::ceil(y1)) + 1 - iy0);
}

Placement buildPlacement(const std::vector<MacroInfo>& macros, const AlignResult& al,
                         const std::vector<CompPlacement>& cp, const Options& o) {
  const int n = int(macros.size());
  Placement P;
  P.T.assign(n, identity()); P.placed.assign(n, 0); P.note.assign(n, ""); P.bbox.assign(n, cv::Rect());
  std::vector<double> sig;
  for (auto& c : cp) if (c.localized) sig.push_back(scaleOf(c.H));
  if (!sig.empty()) {
    std::sort(sig.begin(), sig.end());
    double sref = sig[sig.size() / 2];
    P.mapValid = true;
    P.k = o.scale / sref;
    for (size_t c = 0; c < al.comps.size(); ++c)
      for (int i : al.comps[c]) {
        if (cp[c].localized) { P.T[i] = mul(scaling(P.k), mul(cp[c].H, al.G[i])); P.placed[i] = 1; }
        else P.note[i] = "group not reliably located on the map: not placed (" + cp[c].note + ")";
      }
  } else {
    size_t best = 0;
    for (size_t c = 1; c < al.comps.size(); ++c) if (al.comps[c].size() > al.comps[best].size()) best = c;
    for (size_t c = 0; c < al.comps.size(); ++c)
      for (int i : al.comps[c]) {
        if (c == best) { P.T[i] = mul(scaling(o.scale), al.G[i]); P.placed[i] = 1; }
        else P.note[i] = "map localisation failed; only the largest group is rendered, this one is reported but not placed";
      }
  }
  bool any = false;
  for (int i = 0; i < n; ++i) {
    if (!P.placed[i]) continue;
    P.bbox[i] = bboxOf(P.T[i], macros[i].width, macros[i].height);
    P.canvas = any ? (P.canvas | P.bbox[i]) : P.bbox[i];
    any = true;
  }
  return P;
}

}  // namespace pcb
