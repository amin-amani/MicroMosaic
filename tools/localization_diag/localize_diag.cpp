// Traced reproduction of the product's direct map localization (MM-020). Diagnostics only.
//
// The product translation unit is included so that loading, preprocessing, SIFT, the matcher, the similarity
// fit and the hull/area helpers are the product's own code. Only the multiscale loop of localizeOnMap() is
// mirrored here, to record what it discards. Variant "native" calls the unmodified analyzeMacro().
// This program has no access to any layout reference.
#include "../../src/analysis.cpp"

#include <chrono>
#include <cmath>
#include <cstring>
#include <fstream>
#include <map>
#include <set>
#include <sstream>

using namespace pcb;

namespace {

// ------------------------------------------------------------------------------------------- variants
struct Params {
  std::string name = "baseline";
  int macroSift = 2500;          // 0 = unlimited
  int mapSift = 6000;            // 0 = unlimited
  double mapCap = 3000;          // long side of the map used for features; 0 = full resolution
  double claheClip = 2.0;        // 0 = no CLAHE (applies to map and macros)
  double ratio = 0.85;
  std::string model = "similarity";  // similarity | affine
  int maxIters = 4000;
  double confidence = 0.999;
};

bool variant(const std::string& n, Params& p) {
  p = Params();
  p.name = n;
  if (n == "baseline" || n == "native") return true;
  if (n == "macro_sift_unlimited") { p.macroSift = 0; return true; }
  if (n == "ratio_075") { p.ratio = 0.75; return true; }
  if (n == "clahe_off") { p.claheClip = 0; return true; }
  if (n == "clahe_clip4") { p.claheClip = 4.0; return true; }
  if (n == "affine_full") { p.model = "affine"; return true; }
  if (n == "ransac_budget") { p.maxIters = 40000; p.confidence = 0.99999; return true; }
  if (n == "map_sift_unlimited") { p.mapSift = 0; return true; }
  if (n == "map_full_res") { p.mapCap = 0; return true; }
  return false;
}

// ------------------------------------------------------------------------------------------- JSON
std::string str(const std::string& s) {
  std::string o = "\"";
  for (unsigned char c : s) {
    if (c == '"' || c == '\\') { o += '\\'; o += char(c); }
    else if (c < 0x20) { char b[8]; std::snprintf(b, sizeof b, "\\u%04x", c); o += b; }
    else o += char(c);
  }
  return o + "\"";
}
std::string num(double v) {  // unavailable or non-finite is null, never 0
  if (!std::isfinite(v)) return "null";
  char b[40];
  std::snprintf(b, sizeof b, "%.10g", v);
  return b;
}
const double NA = std::nan("");

// ------------------------------------------------------------------------------------------- geometry
struct Shape { double det = NA, sigmaMax = NA, sigmaMin = NA, anisotropy = NA; };

Shape shapeOf(const Aff& T) {
  Shape s;
  cv::Matx22d A(T(0, 0), T(0, 1), T(1, 0), T(1, 1));
  s.det = A(0, 0) * A(1, 1) - A(0, 1) * A(1, 0);
  cv::Mat w;
  cv::SVD::compute(cv::Mat(A), w, cv::SVD::NO_UV);
  s.sigmaMax = w.at<double>(0); s.sigmaMin = w.at<double>(1);
  if (s.sigmaMin > 1e-12) s.anisotropy = s.sigmaMax / s.sigmaMin;
  return s;
}

bool degenerate(const Shape& s) {  // reflected, collapsed or strongly distorted
  return !(s.det > 0) || !(s.sigmaMin > 1e-9) || !(s.anisotropy <= 4.0);
}

bool lsqAffine(const std::vector<cv::Point2f>& src, const std::vector<cv::Point2f>& dst,
               const std::vector<char>& mask, Aff& out) {
  std::vector<cv::Point2d> P, Q;
  for (size_t i = 0; i < src.size(); ++i)
    if (mask[i]) { P.emplace_back(src[i].x, src[i].y); Q.emplace_back(dst[i].x, dst[i].y); }
  if (P.size() < 3) return false;
  cv::Point2d cp(0, 0), cq(0, 0);
  for (size_t i = 0; i < P.size(); ++i) { cp += P[i]; cq += Q[i]; }
  cp *= 1.0 / P.size(); cq *= 1.0 / Q.size();
  cv::Matx22d S(0, 0, 0, 0), C(0, 0, 0, 0);
  for (size_t i = 0; i < P.size(); ++i) {
    cv::Point2d p = P[i] - cp, q = Q[i] - cq;
    S += cv::Matx22d(p.x * p.x, p.x * p.y, p.x * p.y, p.y * p.y);
    C += cv::Matx22d(q.x * p.x, q.x * p.y, q.y * p.x, q.y * p.y);
  }
  double det = S(0, 0) * S(1, 1) - S(0, 1) * S(1, 0), tr = S(0, 0) + S(1, 1);
  if (!(det > 1e-9 * tr * tr)) return false;  // collinear or coincident points
  cv::Matx22d A = C * S.inv();
  out = Aff(A(0, 0), A(0, 1), cq.x - (A(0, 0) * cp.x + A(0, 1) * cp.y),
            A(1, 0), A(1, 1), cq.y - (A(1, 0) * cp.x + A(1, 1) * cp.y));
  return true;
}

// Similarity: at the default budget this is the product function itself. Otherwise a mirror of
// ransacSimilarity() with a different budget or a full affine model and the same refinement schedule.
SimFit fitModel(const std::vector<cv::Point2f>& src, const std::vector<cv::Point2f>& dst, const Params& p) {
  if (p.model == "similarity" && p.maxIters == 4000 && p.confidence == 0.999)
    return ransacSimilarity(src, dst, 8.0, 4.0);
  SimFit f;
  if (src.size() < 4) return f;
  std::vector<uchar> inl;
  cv::Mat M = p.model == "affine"
      ? cv::estimateAffine2D(src, dst, inl, cv::RANSAC, 8.0, p.maxIters, p.confidence, 10)
      : cv::estimateAffinePartial2D(src, dst, inl, cv::RANSAC, 8.0, p.maxIters, p.confidence, 10);
  if (M.empty()) return f;
  Aff T = matToAff(M);
  std::vector<char> mask(src.size(), 0);
  double t = 8.0;
  for (int it = 0; it < 6; ++it) {
    int cnt = 0;
    for (size_t i = 0; i < src.size(); ++i) {
      cv::Point2d q = apply(T, {src[i].x, src[i].y});
      mask[i] = std::hypot(q.x - dst[i].x, q.y - dst[i].y) <= t;
      cnt += mask[i];
    }
    if (cnt < 3) return f;
    Aff T2;
    if (!(p.model == "affine" ? lsqAffine(src, dst, mask, T2) : fitSimilarity(src, dst, &mask, T2))) return f;
    T = T2;
    t = std::max(4.0, t * 0.6);
  }
  double se = 0;
  int n = 0;
  for (size_t i = 0; i < src.size(); ++i) {
    cv::Point2d q = apply(T, {src[i].x, src[i].y});
    double e = std::hypot(q.x - dst[i].x, q.y - dst[i].y);
    mask[i] = e <= 4.0;
    if (mask[i]) { se += e * e; ++n; }
  }
  if (n < 3) return f;
  f.ok = true; f.T = T; f.inl = mask; f.n = n; f.rms = std::sqrt(se / n);
  return f;
}

cv::Mat prep(const cv::Mat& bgr, const Params& p) {
  if (p.claheClip == 2.0) return prepGray(bgr);
  cv::Mat g, o;
  cv::cvtColor(bgr, g, cv::COLOR_BGR2GRAY);
  if (p.claheClip <= 0) return g;
  cv::createCLAHE(p.claheClip, cv::Size(8, 8))->apply(g, o);
  return o;
}

MapData loadMapFor(const Options& o, const Params& p) {
  if (p.mapSift == 6000 && p.mapCap == 3000 && p.claheClip == 2.0) return loadMap(o);
  MapData m;
  m.path = o.mapPath;
  m.color = loadColor(o.mapPath);
  double ls = std::max(m.color.cols, m.color.rows);
  double ms = p.mapCap > 0 ? std::min(1.0, p.mapCap / ls) : 1.0;
  cv::Mat work;
  if (ms < 1) cv::resize(m.color, work, cv::Size(), ms, ms, cv::INTER_AREA); else work = m.color;
  detectSift(prep(work, p), p.mapSift, m.kps, m.desc);
  for (auto& k : m.kps) { k.pt.x = float(k.pt.x / ms); k.pt.y = float(k.pt.y / ms); }
  if (m.kps.size() < 20) throw UserError("map image has too few features");
  return m;
}

struct Macro { bool direct = false; int inliers = 0; double rms = NA; std::string note = "no_candidate"; Aff T = identity(); };

std::string affJson(const Aff& T) {
  std::string s = "[";
  for (int i = 0; i < 6; ++i) s += (i ? "," : "") + num(T.val[i]);
  return s + "]";
}

// Mirrors analyzeMacro() up to localization, then the loop of localizeOnMap().
Macro trace(const cv::Mat& img, const MapData& map, const Options& o, const Params& p, std::ostream& out) {
  const int width = img.cols, height = img.rows;
  double longSide = std::max(width, height);
  double workScale = std::min(1.0, o.workSize / longSide);
  cv::Mat work;
  if (workScale < 1) cv::resize(img, work, cv::Size(), workScale, workScale, cv::INTER_AREA); else work = img;
  cv::Mat workGray = prep(work, p);

  double workLong = std::max(workGray.cols, workGray.rows);
  Macro best;
  int bestIndex = -1, index = 0;
  Aff bestT = identity();
  std::vector<double> tried;
  std::vector<std::string> attempts;
  for (double L : {1600.0, 1200.0, 800.0, 500.0, 300.0}) {
    double Lw = std::min(L, workLong);
    if (std::find(tried.begin(), tried.end(), Lw) != tried.end()) continue;
    tried.push_back(Lw);
    auto t0 = std::chrono::steady_clock::now();
    double f = Lw / workLong;
    cv::Mat g;
    if (f < 1) cv::resize(workGray, g, cv::Size(), f, f, cv::INTER_AREA); else g = workGray;
    std::vector<cv::KeyPoint> kp;
    cv::Mat d;
    detectSift(g, p.macroSift, kp, d);
    double sTot = f * workScale;

    std::string gate, others;
    int pairs = -1;
    SimFit fit;
    double ratio = NA, sc = NA, spread = NA, cx = NA, cy = NA;
    Shape shape;
    std::vector<cv::DMatch> mt;
    if (kp.size() < 10) {
      gate = "too_few_keypoints";  // as the product: the note is left unchanged
    } else {
      ratioMatches(d, map.desc, float(p.ratio), mt);
      pairs = int(mt.size());
      if (mt.size() < 10) {
        gate = best.note = "few_matches";
      } else {
        std::vector<cv::Point2f> src, dst;
        for (auto& x : mt) {
          src.emplace_back(float(kp[x.queryIdx].pt.x / sTot), float(kp[x.queryIdx].pt.y / sTot));
          dst.push_back(map.kps[x.trainIdx].pt);
        }
        fit = fitModel(src, dst, p);
        if (!fit.ok) {
          gate = best.note = "ransac_failed";
        } else {
          ratio = double(fit.n) / mt.size();
          sc = scaleOf(fit.T);
          shape = shapeOf(fit.T);
          auto fp = footprint(fit.T, width, height);
          cv::Point2d c(0, 0);
          for (auto& q : fp) { c.x += q.x / 4; c.y += q.y / 4; }
          cx = c.x; cy = c.y;
          double W = map.color.cols, H = map.color.rows;
          spread = hullArea(dst, fit.inl) / std::max(1.0, polyArea(fp));
          std::vector<std::string> failed;  // in the product's order; the first one decides
          if (p.model == "affine" && degenerate(shape)) failed.push_back("degenerate_model");
          if (fit.n < 10) failed.push_back("few_inliers");
          if (ratio < 0.12) failed.push_back("low_inlier_ratio");
          if (sc < 0.003 || sc > 3) failed.push_back("implausible_scale");
          if (c.x < -0.1 * W || c.x > 1.1 * W || c.y < -0.1 * H || c.y > 1.1 * H) failed.push_back("outside_map");
          if (spread < 0.04) failed.push_back("poor_spread");
          if (!failed.empty()) {
            gate = best.note = failed[0];
            for (size_t i = 1; i < failed.size(); ++i) others += (i > 1 ? "," : "") + str(failed[i]);
          } else {
            gate = "passed";
            if (fit.n > best.inliers) {  // strict: on a tie the earlier (larger) scale stays
              best.inliers = fit.n; best.rms = fit.rms; best.note = "ok"; bestT = fit.T; bestIndex = index;
            }
          }
        }
      }
    }
    double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    std::ostringstream a;
    a << "{\"long_side\":" << num(Lw) << ",\"resize_factor\":" << num(f) << ",\"keypoints\":" << kp.size()
      << ",\"knn_queries\":" << (pairs < 0 ? std::string("null") : std::to_string(d.rows))
      << ",\"ratio_survivors\":" << (pairs < 0 ? std::string("null") : std::to_string(pairs))
      << ",\"fit_ok\":" << (fit.ok ? "true" : "false")
      << ",\"inliers\":" << (fit.ok ? std::to_string(fit.n) : std::string("null"))
      << ",\"inlier_ratio\":" << num(ratio) << ",\"rms_map_px\":" << num(fit.ok ? fit.rms : NA)
      << ",\"transform_macro_to_map\":" << (fit.ok ? affJson(fit.T) : std::string("null"))
      << ",\"scale_map_px_per_macro_px\":" << num(sc) << ",\"center_map_px\":["
      << num(cx) << "," << num(cy) << "],\"spread\":" << num(spread) << ",\"determinant\":" << num(shape.det)
      << ",\"singular_values\":[" << num(shape.sigmaMax) << "," << num(shape.sigmaMin)
      << "],\"anisotropy\":" << num(shape.anisotropy) << ",\"gate\":" << str(gate)
      << ",\"also_failed\":[" << others << "],\"time_ms\":" << num(ms) << "}";
    attempts.push_back(a.str());
    ++index;
  }
  best.direct = best.inliers > 0;
  best.T = bestT;
  if (best.direct) best.note = "ok";
  Shape s = best.direct ? shapeOf(bestT) : Shape();
  out << ",\"winner\":" << (best.direct ? std::to_string(bestIndex) : std::string("null"))
      << ",\"transform_macro_to_map\":" << (best.direct ? affJson(bestT) : std::string("null"))
      << ",\"suspicious_geometry\":" << (best.direct && s.anisotropy > 1.15 ? "true" : "false")
      << ",\"attempts\":[";
  for (size_t i = 0; i < attempts.size(); ++i) out << (i ? "," : "") << attempts[i];
  out << "]";
  return best;
}

// ------------------------------------------------------------------------------------------- staged (MM-021)
long peakRssKb() {  // Linux only; -1 where unavailable
  std::ifstream in("/proc/self/status");
  for (std::string line; std::getline(in, line);)
    if (line.rfind("VmHWM:", 0) == 0) return std::stol(line.substr(6));
  return -1;
}

double msSince(std::chrono::steady_clock::time_point t) {
  return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count();
}

// Ordered fallback in one process: the next stage runs only after a valid miss. A stage that throws ends
// the image as invalid. Map features are prepared on first use and shared by stages with equal settings.
void runStaged(const Options& o, const std::vector<std::string>& route, const std::vector<std::string>& files,
               long long seed, const std::string& outPath, std::chrono::steady_clock::time_point started) {
  std::map<std::string, MapData> maps;
  std::ostringstream body, preparations;
  int mapWidth = 0, mapHeight = 0;
  auto mapFor = [&](const Params& p) -> const MapData& {
    const std::string key = num(p.mapSift) + "/" + num(p.mapCap) + "/" + num(p.claheClip);
    auto found = maps.find(key);
    if (found != maps.end()) return found->second;
    auto t0 = std::chrono::steady_clock::now();
    MapData m = loadMapFor(o, p);
    mapWidth = m.color.cols; mapHeight = m.color.rows;
    preparations << (maps.empty() ? "" : ",") << "{\"for\":" << str(p.name) << ",\"keypoints\":" << m.kps.size()
                 << ",\"time_ms\":" << num(msSince(t0)) << "}";
    return maps.emplace(key, std::move(m)).first->second;
  };
  for (size_t i = 0; i < files.size(); ++i) {
    auto start = std::chrono::steady_clock::now();
    std::ostringstream stages;
    std::string winner, error;
    Macro result;
    int w = 0, h = 0;
    cv::Mat img;
    try {
      img = loadColor(files[i]);
      w = img.cols; h = img.rows;
    } catch (const std::exception& e) {
      error = e.what();
    }
    for (size_t s = 0; s < route.size() && error.empty() && winner.empty(); ++s) {
      Params p;
      variant(route[s], p);
      const MapData& map = mapFor(p);  // a failure here fails the whole run
      auto t0 = std::chrono::steady_clock::now();
      std::ostringstream unused;
      Macro r;
      try {
        r = trace(img, map, o, p, unused);
      } catch (const std::exception& e) {
        error = e.what();
        r = Macro();
        r.note = "error";
      }
      stages << (s ? "," : "") << "{\"variant\":" << str(p.name) << ",\"direct\":" << (r.direct ? "true" : "false")
             << ",\"inliers\":" << r.inliers << ",\"note\":" << str(r.note) << ",\"time_ms\":" << num(msSince(t0))
             << "}";
      if (r.direct) { winner = p.name; result = r; }
    }
    body << (i ? ",\n" : "\n") << "{\"name\":" << str(std::filesystem::path(files[i]).filename().string())
         << ",\"width\":" << w << ",\"height\":" << h << ",\"direct\":" << (winner.empty() ? "false" : "true")
         << ",\"winner_variant\":" << (winner.empty() ? std::string("null") : str(winner))
         << ",\"inliers\":" << result.inliers << ",\"rms_map_px\":" << num(winner.empty() ? NA : result.rms)
         << ",\"transform_macro_to_map\":" << (winner.empty() ? std::string("null") : affJson(result.T))
         << ",\"error\":" << (error.empty() ? "null" : str(error)) << ",\"time_ms\":" << num(msSince(start))
         << ",\"stages\":[" << stages.str() << "]}";
  }
  const long rss = peakRssKb();
  std::ofstream out(outPath, std::ios::binary);
  out << "{\"schema_version\":1,\"tool\":\"pcb-localize-diag\",\"mode\":\"staged\",\"route\":[";
  for (size_t i = 0; i < route.size(); ++i) out << (i ? "," : "") << str(route[i]);
  out << "],\"opencv_version\":" << str(CV_VERSION) << ",\"threads\":" << cv::getNumThreads()
      << ",\"seed\":" << (seed < 0 ? std::string("null") : std::to_string(seed))
      << ",\"map\":{\"width\":" << mapWidth << ",\"height\":" << mapHeight << "},\"map_preparations\":["
      << preparations.str() << "],\"wall_ms\":" << num(msSince(started))
      << ",\"peak_rss_kb\":" << (rss < 0 ? std::string("null") : std::to_string(rss)) << ",\"macros\":["
      << body.str() << "\n]}\n";
  out.close();
  if (!out) throw UserError("cannot write " + outPath);
}

int selfTest() {
  int failed = 0;
  auto check = [&](bool ok, const char* what) { if (!ok) { std::cerr << "self-test failed: " << what << "\n"; ++failed; } };
  cv::RNG r(7);
  std::vector<cv::Point2f> src, dst, mirrored, line;
  Aff truth(0.6, -0.1, 40, 0.12, 0.7, 25);
  for (int i = 0; i < 80; ++i) {
    cv::Point2d p(r.uniform(0.0, 1000.0), r.uniform(0.0, 600.0)), q = apply(truth, p);
    if (i % 4 == 0) q = {r.uniform(0.0, 800.0), r.uniform(0.0, 600.0)};  // outliers
    src.emplace_back(float(p.x), float(p.y));
    dst.emplace_back(float(q.x), float(q.y));
    mirrored.emplace_back(float(1000 - p.x), float(p.y));
    line.emplace_back(float(i), float(2 * i));
  }
  Params a;
  variant("affine_full", a);
  SimFit f = fitModel(src, dst, a);
  check(f.ok && f.n >= 55 && std::abs(f.T(0, 0) - 0.6) < 0.01 && std::abs(f.T(1, 0) - 0.12) < 0.01, "affine with outliers");
  SimFit m = fitModel(src, mirrored, a);
  check(m.ok && degenerate(shapeOf(m.T)), "reflection is rejected");
  Aff out;
  check(!lsqAffine(line, line, std::vector<char>(line.size(), 1), out), "collinear points");
  check(degenerate(shapeOf(Aff(1, 0, 0, 0, 0.1, 0))), "distortion");
  check(!degenerate(shapeOf(Aff(1, 0, 0, 0, 1, 0))), "identity");
  check(!fitModel({}, {}, a).ok, "no points");
  check(num(NA) == "null" && num(INFINITY) == "null", "non-finite is null");
  return failed ? 1 : 0;
}

}  // namespace

int main(int argc, char** argv) {
  const char* usage =
      "usage: pcb-localize-diag --map FILE --macros DIR --variant NAME --out NEW_FILE [--seed N] [--threads N]\n"
      "       pcb-localize-diag --map FILE --macros DIR --route V1[,V2...] --out NEW_FILE [--seed N] [--threads N]\n"
      "       pcb-localize-diag --self-test\n"
      "variants: native baseline macro_sift_unlimited ratio_075 clahe_off clahe_clip4 affine_full\n"
      "          ransac_budget map_sift_unlimited map_full_res\n";
  try {
    const auto started = std::chrono::steady_clock::now();
    Options o;
    std::string name, outPath, routeText;
    long long seed = -1;
    for (int i = 1; i < argc; ++i) {
      std::string a = argv[i];
      auto value = [&]() -> std::string {
        if (i + 1 >= argc) throw UserError("missing value for " + a);
        return argv[++i];
      };
      if (a == "--self-test") return selfTest();
      if (a == "--help") { std::cout << usage; return 0; }
      if (a == "--map") o.mapPath = value();
      else if (a == "--macros") o.macroDir = value();
      else if (a == "--variant") name = value();
      else if (a == "--route") routeText = value();
      else if (a == "--out") outPath = value();
      else if (a == "--seed") seed = std::stoll(value());
      else if (a == "--threads") cv::setNumThreads(std::stoi(value()));
      else throw UserError("unknown argument " + a);
    }
    Params p;
    std::vector<std::string> route;
    if (!routeText.empty()) {
      std::stringstream list(routeText + ",");
      std::set<std::string> seen;
      for (std::string stage; std::getline(list, stage, ',');) {
        if (stage == "native" || !variant(stage, p) || !seen.insert(stage).second)
          throw UserError("invalid or repeated route stage: " + stage);
        route.push_back(stage);
      }
      if (route.empty() || !name.empty()) throw UserError("use exactly one of --variant and --route");
    }
    if (o.mapPath.empty() || o.macroDir.empty() || outPath.empty() || (route.empty() && !variant(name, p))) {
      std::cerr << usage;
      return 2;
    }
    if (std::filesystem::exists(outPath)) throw UserError("output exists: " + outPath);
    if (seed >= 0) cv::theRNG().state = seed == 0 ? uint64_t(1) : uint64_t(seed);
    const auto files = listImages(o.macroDir);
    if (files.empty()) throw UserError("no macro images");
    if (!route.empty()) {
      runStaged(o, route, files, seed, outPath, started);
      return 0;
    }
    auto t0 = std::chrono::steady_clock::now();
    MapData map = loadMapFor(o, p);
    double mapMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();

    std::ostringstream body;
    for (size_t i = 0; i < files.size(); ++i) {
      auto start = std::chrono::steady_clock::now();
      std::ostringstream details;
      Macro r;
      std::string error;
      int w = 0, h = 0;
      try {
        if (p.name == "native") {
          MacroInfo m;
          m.path = files[i];
          analyzeMacro(m, map, o);
          w = m.width; h = m.height;
          r.direct = m.mapLocalized; r.note = m.mapNote; r.inliers = m.mapInliers;
          if (m.mapLocalized) {
            r.rms = m.mapRms;
            details << ",\"transform_macro_to_map\":" << affJson(m.toMap);
          }
        } else {
          cv::Mat img = loadColor(files[i]);
          w = img.cols; h = img.rows;
          r = trace(img, map, o, p, details);
        }
      } catch (const std::exception& e) {
        error = e.what();
        r = Macro();
        r.note = "error";
        details.str("");
      }
      double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
      body << (i ? ",\n" : "\n") << "{\"name\":" << str(std::filesystem::path(files[i]).filename().string())
           << ",\"width\":" << w << ",\"height\":" << h << ",\"direct\":" << (r.direct ? "true" : "false")
           << ",\"inliers\":" << r.inliers << ",\"rms_map_px\":" << num(r.direct ? r.rms : NA)
           << ",\"note\":" << str(r.note) << ",\"error\":" << (error.empty() ? "null" : str(error))
           << ",\"time_ms\":" << num(ms) << details.str() << "}";
    }

    std::ofstream out(outPath, std::ios::binary);
    out << "{\"schema_version\":1,\"tool\":\"pcb-localize-diag\",\"variant\":" << str(p.name)
        << ",\"parameters\":{\"macro_sift\":" << p.macroSift << ",\"map_sift\":" << p.mapSift
        << ",\"map_long_side_cap\":" << num(p.mapCap) << ",\"clahe_clip\":" << num(p.claheClip)
        << ",\"ratio\":" << num(p.ratio) << ",\"model\":" << str(p.model) << ",\"ransac_iterations\":" << p.maxIters
        << ",\"ransac_confidence\":" << num(p.confidence) << ",\"work_size\":" << o.workSize
        << "},\"opencv_version\":" << str(CV_VERSION) << ",\"threads\":" << cv::getNumThreads()
        << ",\"seed\":" << (seed < 0 ? std::string("null") : std::to_string(seed))
        << ",\"map\":{\"width\":" << map.color.cols << ",\"height\":" << map.color.rows
        << ",\"keypoints\":" << map.kps.size() << ",\"time_ms\":" << num(mapMs) << "},\"macros\":[" << body.str()
        << "\n]}\n";
    out.close();
    if (!out) throw UserError("cannot write " + outPath);
    return 0;
  } catch (const std::exception& e) {
    std::cerr << "error: " << e.what() << "\n";
    return 2;
  }
}
