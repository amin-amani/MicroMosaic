// CTest cases. Everything runs on synthetic data generated here (no real photos, no downloads).
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>
#include <unistd.h>
#include "pipeline.hpp"

namespace fs = std::filesystem;
using namespace pcb;

#define CHECK_THROWS(expr)                                                                      \
  do {                                                                                          \
    bool thrown_ = false;                                                                       \
    try { expr; } catch (const std::exception&) { thrown_ = true; }                             \
    if (!thrown_) { std::cerr << "CHECK_THROWS failed: " #expr " at line " << __LINE__ << std::endl; return 1; } \
  } while (0)

#define CHECK(c)                                                                         \
  do {                                                                                   \
    if (!(c)) { std::cerr << "CHECK failed: " #c " at line " << __LINE__ << std::endl; return 1; } \
  } while (0)

struct Dataset {
  fs::path root, macros, map;
  std::vector<std::string> names;
  std::vector<Aff> A;  // ground truth: macro px -> truth px
  Aff truthToMap;
  cv::Mat truth;
  int mw = 760, mh = 700;
};

static cv::Mat makeTruth() {
  cv::RNG rng(42);
  cv::Mat img(1300, 1920, CV_8UC3, cv::Scalar(60, 110, 30));
  for (int i = 0; i < 900; ++i) {
    cv::Scalar c(rng.uniform(0, 255), rng.uniform(0, 255), rng.uniform(0, 255));
    cv::Point p(rng.uniform(0, 1920), rng.uniform(0, 1300));
    int k = rng.uniform(0, 3), s = rng.uniform(5, 110);
    if (k == 0) cv::rectangle(img, p, p + cv::Point(s, rng.uniform(5, 80)), c, rng.uniform(0, 2) ? -1 : 2);
    else if (k == 1) cv::circle(img, p, s / 2 + 2, c, rng.uniform(0, 2) ? -1 : 2);
    else cv::line(img, p, p + cv::Point(rng.uniform(-150, 150), rng.uniform(-150, 150)), c, rng.uniform(1, 5));
  }
  for (int i = 0; i < 160; ++i) {
    std::string t;
    for (int k = 0, n = rng.uniform(2, 6); k < n; ++k) t += char('A' + rng.uniform(0, 26));
    cv::putText(img, t + std::to_string(rng.uniform(1, 99)), cv::Point(rng.uniform(0, 1800), rng.uniform(20, 1290)),
                cv::FONT_HERSHEY_SIMPLEX, rng.uniform(0.5, 1.6), cv::Scalar(rng.uniform(150, 255), 255, 255), rng.uniform(1, 3));
  }
  cv::Mat noise(img.size(), CV_8UC3);
  rng.fill(noise, cv::RNG::NORMAL, cv::Scalar::all(0), cv::Scalar::all(4));
  img += noise;
  return img;
}

static Dataset makeDataset(const std::string& tag) {
  Dataset d;
  d.root = fs::temp_directory_path() / ("pcbmosaic_" + tag + "_" + std::to_string(getpid()));
  fs::remove_all(d.root);
  d.macros = d.root / "macros";
  fs::create_directories(d.macros);
  d.truth = makeTruth();
  struct P { int x, y; double rot, sc, gain; const char* name; };
  // the macro at (1100,550) is deliberately missing -> uncovered corner; names are unrelated to the layout
  std::vector<P> ps = {{60, 50, 1.2, 1.0, 1.0, "m_07"},   {580, 50, -0.8, 1.02, 0.92, "m_02"}, {1100, 50, 0.5, 0.985, 1.08, "m_09"},
                       {60, 550, -1.5, 1.01, 0.96, "m_01"}, {580, 550, 0.9, 0.99, 1.04, "m_05"}};
  for (auto& p : ps) {
    double a = p.rot * CV_PI / 180, s = p.sc;
    cv::Point2d cT(p.x + d.mw / 2.0, p.y + d.mh / 2.0), cM((d.mw - 1) / 2.0, (d.mh - 1) / 2.0);
    Aff R(s * std::cos(a), -s * std::sin(a), 0, s * std::sin(a), s * std::cos(a), 0);
    cv::Point2d rc = apply(R, cM);
    Aff A(R(0, 0), R(0, 1), cT.x - rc.x, R(1, 0), R(1, 1), cT.y - rc.y);
    cv::Mat m;
    cv::warpAffine(d.truth, m, cv::Mat(A), cv::Size(d.mw, d.mh), cv::INTER_LINEAR | cv::WARP_INVERSE_MAP, cv::BORDER_CONSTANT);
    m.convertTo(m, -1, p.gain, 0);
    cv::imwrite((d.macros / (std::string(p.name) + ".png")).string(), m);
    d.names.push_back(std::string(p.name) + ".png");
    d.A.push_back(A);
  }
  // overview map: truth at 1/4 size, rotated 90 degrees clockwise, different contrast
  cv::Mat small, map;
  cv::resize(d.truth, small, cv::Size(), 0.25, 0.25, cv::INTER_AREA);
  cv::rotate(small, map, cv::ROTATE_90_CLOCKWISE);
  map.convertTo(map, -1, 0.85, 12);
  d.map = d.root / "map.png";
  cv::imwrite(d.map.string(), map);
  // truth (x,y) -> small (0.25x-0.375, 0.25y-0.375) -> rotated (hs-1-v, u)
  int hs = small.rows;
  d.truthToMap = Aff(0, -0.25, (hs - 1) + 0.375, 0.25, 0, -0.375);
  return d;
}

static Options baseOpts(const Dataset& d, const std::string& out) {
  Options o;
  o.mapPath = d.map.string();
  o.macroDir = d.macros.string();
  o.outputDir = (d.root / out).string();
  return o;
}

static int indexOf(const RunResult& r, const std::string& n) {
  for (size_t i = 0; i < r.names.size(); ++i) if (r.names[i] == n) return int(i);
  return -1;
}

// ---------------------------------------------------------------------------------------------
static int test_unit_math() {
  Aff T(0.9, -0.3, 5, 0.3, 0.9, -7);
  std::vector<cv::Point2d> s, d;
  for (int i = 0; i < 20; ++i) { cv::Point2d p(i * 13 % 50, i * 7 % 40); s.push_back(p); d.push_back(apply(T, p)); }
  Aff F;
  CHECK(fitSimilarity(s, d, nullptr, F));
  for (int i = 0; i < 6; ++i) CHECK(std::abs(F.val[i] - T.val[i]) < 1e-9);
  Aff I = mul(T, inv(T));
  CHECK(std::abs(I(0, 0) - 1) < 1e-9 && std::abs(I(0, 2)) < 1e-9);

  Options o;
  o.maxMemoryMB = 300; o.tileSize = 512;
  auto p = planOutput(o, 1000, 1000, 5e6, 1e6);
  CHECK(p.mode == "single");
  auto q = planOutput(o, 100000, 100000, 5e6, 1e6);  // far too large for 300 MB
  CHECK(q.mode == "tiles" && !q.reason.empty());
  o.outputMode = "single";
  bool threw = false;
  try { planOutput(o, 100000, 100000, 5e6, 1e6); } catch (const MemoryLimitError&) { threw = true; }
  CHECK(threw);
  return 0;
}

static int test_alignment_roi() {
  Dataset d = makeDataset("align");
  Options o = baseOpts(d, "full");
  Session s = analyze(o);
  RunResult full = produce(s, o);
  CHECK(full.mapValid);
  for (size_t i = 0; i < full.placed.size(); ++i) CHECK(full.placed[i]);
  CHECK(full.mode == "single");

  // (1) alignment vs ground truth: one global similarity must explain all macro corners
  std::vector<cv::Point2d> P, Q;
  std::vector<cv::Point2d> corners = {{0, 0}, {d.mw - 1.0, 0}, {d.mw - 1.0, d.mh - 1.0}, {0, d.mh - 1.0}};
  for (size_t k = 0; k < d.names.size(); ++k) {
    int i = indexOf(full, d.names[k]);
    CHECK(i >= 0);
    for (auto& c : corners) { P.push_back(apply(d.A[k], c)); Q.push_back(apply(full.T[i], c)); }
  }
  Aff truthToOut;
  CHECK(fitSimilarity(P, Q, nullptr, truthToOut));
  double se = 0;
  for (size_t i = 0; i < P.size(); ++i) { auto e = apply(truthToOut, P[i]) - Q[i]; se += e.x * e.x + e.y * e.y; }
  double rms = std::sqrt(se / P.size());
  std::cout << "alignment RMS vs truth: " << rms << " px, angle " << angleDeg(truthToOut) << ", scale " << scaleOf(truthToOut) << "\n";
  CHECK(rms < 1.5);
  CHECK(std::abs(angleDeg(truthToOut) - 90.0) < 1.5);  // the map is rotated by 90 deg; output follows the map
  CHECK(std::abs(scaleOf(truthToOut) - 1.0) < 0.04);

  // (2) absolute placement w.r.t. the map
  double me = 0;
  for (size_t k = 0; k < d.names.size(); ++k) {
    int i = indexOf(full, d.names[k]);
    cv::Point2d c(d.mw / 2.0, d.mh / 2.0);
    auto want = apply(d.truthToMap, apply(d.A[k], c));
    auto got = full.outToMap(apply(full.T[i], c));
    me = std::max(me, std::hypot(want.x - got.x, want.y - got.y));
  }
  std::cout << "max centre error on map: " << me << " map px\n";
  CHECK(me < 3.0);

  // (3) transparency: uncovered corner vs covered area
  cv::Mat img = cv::imread(full.files[0], cv::IMREAD_UNCHANGED);
  CHECK(img.type() == CV_8UC4 && img.cols == full.width && img.rows == full.height);
  auto at = [&](double x, double y) {
    auto p = apply(truthToOut, {x, y});
    return img.at<cv::Vec4b>(int(std::lround(p.y)), int(std::lround(p.x)))[3];
  };
  CHECK(at(300, 300) == 255);
  CHECK(at(1000, 1000) == 255);
  CHECK(at(1700, 1000) == 0);
  CHECK(full.coveragePercent > 80 && full.coveragePercent < 100);

  // (4) content check: output must show the truth detail (compare luminance at a covered spot)
  {
    cv::Mat g1, g2;
    cv::Rect rt(350, 250, 200, 150);  // in truth px
    cv::Mat tcrop = d.truth(rt), ocrop;
    Aff tt = mul(translation(-0, -0), truthToOut);
    cv::warpAffine(img, ocrop, cv::Mat(tt), d.truth.size(), cv::INTER_LINEAR | cv::WARP_INVERSE_MAP);
    cv::cvtColor(tcrop, g1, cv::COLOR_BGR2GRAY);
    cv::cvtColor(ocrop(rt), g2, cv::COLOR_BGRA2GRAY);
    cv::Mat a, b;
    g1.convertTo(a, CV_32F); g2.convertTo(b, CV_32F);
    cv::Scalar ma, sa, mb, sb;
    cv::meanStdDev(a, ma, sa); cv::meanStdDev(b, mb, sb);
    cv::Mat prod = (a - ma[0]).mul(b - mb[0]);
    double ncc = cv::mean(prod)[0] / (sa[0] * sb[0] + 1e-9);
    std::cout << "content NCC at covered spot: " << ncc << "\n";
    CHECK(ncc > 0.9);
  }

  // (5) ROI: same pixels as the crop of the full result, partly uncovered
  Options ro = baseOpts(d, "roi");
  ro.hasRoi = true;
  ro.roi = cv::Rect2d(60, 200, 200, 200);  // map px
  RunResult roi = produce(s, ro);
  CHECK(roi.mapValid && roi.k == full.k);
  CHECK(roi.width == int(std::lround(200 * full.k)) && roi.height == int(std::lround(200 * full.k)));
  cv::Rect off(roi.region.x - full.region.x, roi.region.y - full.region.y, roi.width, roi.height);
  CHECK((off & cv::Rect(0, 0, full.width, full.height)) == off);
  cv::Mat ri = cv::imread(roi.files[0], cv::IMREAD_UNCHANGED);
  cv::Mat crop = img(off);
  cv::Mat diff;
  cv::absdiff(ri, crop, diff);
  double mx;
  cv::minMaxLoc(diff.reshape(1), nullptr, &mx);
  std::cout << "ROI vs full crop max abs diff: " << mx << "\n";
  CHECK(mx <= 2);
  CHECK(roi.coveragePercent > 20 && roi.coveragePercent < 99.9);  // contains transparent pixels

  // (6) ROI without usable map registration must fail clearly instead of guessing
  Session bad = s;
  for (auto& c : bad.compMap) c.localized = false;
  bool threw = false;
  try { produce(bad, ro); } catch (const UserError& e) { threw = std::string(e.what()).find("roi") != std::string::npos; }
  CHECK(threw);
  fs::remove_all(d.root);
  return 0;
}

static int test_tiles_vs_single() {
  Dataset d = makeDataset("tiles");
  Options o = baseOpts(d, "single");
  o.outputMode = "single";
  Session s = analyze(o);
  RunResult a = produce(s, o);
  Options t = baseOpts(d, "tiles");
  t.outputMode = "tiles"; t.tileSize = 256; t.tileMargin = 16;
  RunResult b = produce(s, t);
  CHECK(b.mode == "tiles" && a.mode == "single");
  CHECK(a.width == b.width && a.height == b.height);
  CHECK(!b.manifestPath.empty() && fs::exists(b.manifestPath));
  cv::Mat ia = cv::imread(a.files[0], cv::IMREAD_UNCHANGED), ib = assembleFromManifest(b.manifestPath);
  CHECK(ia.size() == ib.size() && ia.type() == ib.type());
  cv::Mat diff;
  cv::absdiff(ia, ib, diff);
  double mx;
  cv::minMaxLoc(diff.reshape(1), nullptr, &mx);
  std::cout << "tiles vs single: max abs diff " << mx << ", tiles " << b.files.size() << "\n";
  CHECK(mx <= 2);
  CHECK(std::abs(a.coveragePercent - b.coveragePercent) < 0.01);
  // tile geometry: nominal size honoured except at the right/bottom edge
  cv::FileStorage fsr(b.manifestPath, cv::FileStorage::READ);
  for (auto it = fsr["tiles"].begin(); it != fsr["tiles"].end(); ++it) {
    int x = (int)(*it)["x"], y = (int)(*it)["y"], w = (int)(*it)["width"], h = (int)(*it)["height"];
    CHECK(w == std::min(256, b.width - x) && h == std::min(256, b.height - y));
  }
  CHECK((int)fsr["tile_size"] == 256);
  CHECK(fs::exists(b.diagnosticPath) && fs::exists(b.reportPath));
  fs::remove_all(d.root);
  return 0;
}

static int test_memory_limits() {
  Dataset d = makeDataset("mem");
  Options ref = baseOpts(d, "ref");
  Session s = analyze(ref);
  RunResult r0 = produce(s, ref);
  CHECK(r0.mode == "single");

  Options lim = baseOpts(d, "lim");
  lim.maxMemoryMB = r0.estimatedMB * 0.6;  // single no longer fits, 512px tiles still do
  lim.tileSize = 512;
  RunResult r1 = produce(s, lim);
  CHECK(r1.mode == "tiles");
  CHECK(r1.modeReason.find("memory") != std::string::npos);
  CHECK(r1.width == r0.width && r1.height == r0.height && r1.scale == r0.scale);  // resolution untouched

  Options sg = lim;
  sg.outputMode = "single";
  sg.outputDir = (d.root / "lim_single").string();
  long before = g_renderCalls.load();
  bool threw = false;
  try { produce(s, sg); } catch (const MemoryLimitError& e) { threw = std::string(e.what()).find("--output-mode") != std::string::npos; }
  CHECK(threw);
  CHECK(g_renderCalls.load() == before);          // refused before any canvas buffer was allocated
  CHECK(!fs::exists(fs::path(sg.outputDir) / "mosaic.png"));
  fs::remove_all(d.root);
  return 0;
}

static int test_pair_diagnostics() {
  Dataset d = makeDataset("diag");
  Options o = baseOpts(d, "diag");
  Session s = analyze(o);
  DiagnosticsResult r = writePairDiagnostics(s, o.outputDir);
  CHECK(fs::exists(r.jsonPath) && fs::exists(r.matrixPath) && fs::exists(r.contactPath));
  std::ifstream in(r.jsonPath);
  std::string txt((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  size_t cnt = 0;
  for (size_t p = txt.find("\"name_a\""); p != std::string::npos; p = txt.find("\"name_a\"", p + 1)) ++cnt;
  CHECK(cnt == 10);  // 5 images -> 10 possible pairs, every one is listed
  CHECK(txt.find("\"reason_code\"") != std::string::npos && txt.find("\"overlap_percent\"") != std::string::npos);
  CHECK(s.pairs.size() + s.skipped.size() == 10);  // every pair is either examined or has a recorded skip reason
  cv::Mat m = cv::imread(r.matrixPath);
  CHECK(!m.empty() && m.cols > 5 * 40);
  // accepted pairs of the normal pipeline appear as accepted in the diagnostics
  int acc = 0;
  for (auto& p : s.pairs) acc += p.accepted;
  CHECK(acc >= 4);
  size_t nacc = 0;
  for (size_t p = txt.find("\"status\": \"accepted\""); p != std::string::npos; p = txt.find("\"status\": \"accepted\"", p + 1)) ++nacc;
  CHECK(int(nacc) == acc);
  fs::remove_all(d.root);
  return 0;
}

// ---------------------------------------------------------------------------------------------
// Pair-diagnostics regression tests (deterministic, synthetic).

static size_t countOf(const std::string& txt, const std::string& needle) {
  size_t c = 0;
  for (size_t p = txt.find(needle); p != std::string::npos; p = txt.find(needle, p + 1)) ++c;
  return c;
}

static std::string readAll(const fs::path& p) {
  std::ifstream in(p, std::ios::binary);
  return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

static bool samePairDecision(const PairResult& x, const PairResult& y) {
  if (x.a != y.a || x.b != y.b || x.accepted != y.accepted || x.reason != y.reason) return false;
  if (x.matches != y.matches || x.inliers != y.inliers || x.rms != y.rms || x.overlapFrac != y.overlapFrac || x.spread != y.spread) return false;
  for (int k = 0; k < 6; ++k) if (x.T_ab.val[k] != y.T_ab.val[k]) return false;
  return true;
}

// A hand-built session with 5 images and no descriptors, so no feature matching is involved.
// Pairs: examined (0,1) accepted, (0,2) too_few_matches, (1,2) loop_inconsistent, (2,3) ambiguous_repetitive_pattern;
// skipped by the map prefilter: (0,4), (1,4); everything else (4 pairs) is not in the candidate list.
static Session makeFakeSession() {
  Session s;
  for (int i = 0; i < 5; ++i) {
    MacroInfo m;
    m.name = "img" + std::to_string(i) + ".png";
    m.path = m.name;
    m.width = 200; m.height = 150;
    m.thumb = cv::Mat(30, 40, CV_8UC3, cv::Scalar(40 * i, 60, 200 - 30 * i));
    s.macros.push_back(m);
  }
  auto mk = [](int a, int b, bool acc, const std::string& reason) {
    PairResult r; r.a = a; r.b = b; r.accepted = acc; r.reason = reason; r.matches = 20 + a + b;
    return r;
  };
  PairResult p01 = mk(0, 1, true, ""); p01.loopStatus = "loop_verified"; p01.alignRms = 0.25;
  PairResult p02 = mk(0, 2, false, "too_few_matches"); p02.detail = "mutual matches 7 < 15";
  PairResult p12 = mk(1, 2, false, "loop_inconsistent (residual 9.0 px > 4.0 px)");
  PairResult p23 = mk(2, 3, false, "ambiguous_repetitive_pattern"); p23.detail = "a second model has 40 inliers";
  s.pairs = {p01, p02, p12, p23};
  s.skipped = {{0, 4, 900.0, 500.0}, {1, 4, 800.0, 450.0}};
  s.pairsSkippedByMap = 2;
  return s;
}

static int test_pair_diagnostics_accounting() {
  Session s = makeFakeSession();
  std::vector<PairResult> before = s.pairs;
  fs::path out = fs::temp_directory_path() / ("pcbmosaic_diag_acc_" + std::to_string(getpid()));
  fs::remove_all(out);
  DiagnosticsResult r = writePairDiagnostics(s, out.string());
  CHECK(fs::exists(r.jsonPath) && fs::exists(r.matrixPath) && fs::exists(r.contactPath));
  CHECK(r.correspondencePaths.empty());  // no rejected pair has a model -> no correspondence images
  std::string txt = readAll(r.jsonPath);

  // every one of the 10 possible pairs is listed exactly once and accounted for
  CHECK(countOf(txt, "\"name_a\"") == 10);
  CHECK(txt.find("\"possible_pairs\": 10") != std::string::npos);
  CHECK(txt.find("\"pairs_examined_by_pipeline\": 4") != std::string::npos);
  CHECK(txt.find("\"pairs_not_examined\": 6") != std::string::npos);
  CHECK(countOf(txt, "\"status\": \"accepted\"") == 1);
  CHECK(countOf(txt, "\"status\": \"rejected\"") == 1);
  CHECK(countOf(txt, "\"status\": \"ambiguous\"") == 2);      // loop_inconsistent + ambiguous_repetitive_pattern
  CHECK(countOf(txt, "\"status\": \"not_examined\"") == 6);
  CHECK(countOf(txt, "\"reason_code\": \"skipped_by_map_prefilter\"") == 2);
  CHECK(countOf(txt, "\"reason_code\": \"not_in_candidate_list\"") == 4);
  CHECK(countOf(txt, "\"reason_code\": \"too_few_matches\"") == 1);
  CHECK(countOf(txt, "\"reason_code\": \"loop_inconsistent\"") == 1);
  CHECK(countOf(txt, "\"reason_code\": \"ambiguous_repetitive_pattern\"") == 1);
  // the skipped pairs are explained with the numbers behind the prefilter decision
  CHECK(countOf(txt, "\"centre_distance_map_px\"") == 2 && txt.find("\"limit_map_px\"") != std::string::npos);
  // the loop-inconsistent pair was accepted pairwise and rejected only by the global adjustment
  CHECK(txt.find("\"pairwise_result_before_global_adjustment\": \"accepted\"") != std::string::npos);
  // diagnostic-only matching of non-examined pairs ran (images have no descriptors -> no_features)
  CHECK(countOf(txt, "\"diagnostic_only_matching_outcome\": \"no_features") == 6);

  // returned counters add up to the number of possible pairs
  int statusSum = 0;
  for (auto& kv : r.reasonCounts) if (kv.first.rfind("status:", 0) == 0) statusSum += kv.second;
  CHECK(statusSum == 10);

  // writing diagnostics never changes the pipeline's own results
  CHECK(s.pairs.size() == before.size());
  for (size_t i = 0; i < before.size(); ++i) CHECK(samePairDecision(before[i], s.pairs[i]) && before[i].alignRms == s.pairs[i].alignRms);
  CHECK(s.skipped.size() == 2 && s.pairsSkippedByMap == 2);
  fs::remove_all(out);
  return 0;
}

static int test_pair_diagnostics_errors() {
  Session s = makeFakeSession();
  fs::path root = fs::temp_directory_path() / ("pcbmosaic_diag_err_" + std::to_string(getpid()));
  fs::remove_all(root);
  fs::create_directories(root);

  // 1. output directory cannot be created (its parent is a regular file)
  { std::ofstream(root / "afile") << "x"; }
  CHECK_THROWS(writePairDiagnostics(s, (root / "afile" / "sub").string()));

  // 2. each output file blocked by a directory of the same name -> exception, and no JSON claiming success
  const char* blockers[] = {"pair_matrix.png", "contact_sheet.jpg"};
  for (const char* b : blockers) {
    fs::path o = root / (std::string("blocked_") + b);
    fs::create_directories(o / b);
    CHECK_THROWS(writePairDiagnostics(s, o.string()));
    CHECK(!fs::exists(o / "pair_diagnostics.json"));
  }
  // 3. the JSON file itself cannot be written
  {
    fs::path o = root / "blocked_json";
    fs::create_directories(o / "pair_diagnostics.json");
    CHECK_THROWS(writePairDiagnostics(s, o.string()));
  }

  // 4. success path: new directory, then overwrite of the same directory
  fs::path ok = root / "ok" / "nested";
  DiagnosticsResult r1 = writePairDiagnostics(s, ok.string());
  CHECK(fs::is_regular_file(r1.jsonPath) && fs::file_size(r1.jsonPath) > 100);
  CHECK(fs::is_regular_file(r1.matrixPath) && fs::is_regular_file(r1.contactPath));
  std::string first = readAll(r1.jsonPath);
  DiagnosticsResult r2 = writePairDiagnostics(s, ok.string());
  CHECK(readAll(r2.jsonPath) == first);  // deterministic output

  fs::remove_all(root);
  return 0;
}

static int test_pair_diagnostics_preservation() {
  Dataset d = makeDataset("diagpres");
  Options o = baseOpts(d, "diagpres");
  Session s = analyze(o);
  const int n = int(s.macros.size());
  // 1. matchPair gives identical decisions with and without the diagnostic output, in forward and reverse call order
  //    (the RNG is re-seeded inside matchPair, so results cannot depend on call order or on previous calls)
  std::map<std::pair<int, int>, PairResult> fwd;
  for (int i = 0; i < n; ++i)
    for (int j = i + 1; j < n; ++j) fwd[{i, j}] = matchPair(s.macros[i], s.macros[j], i, j, o);
  for (int i = n - 1; i >= 0; --i)
    for (int j = n - 1; j > i; --j) {
      PairDebug dbg;
      PairResult withDbg = matchPair(s.macros[i], s.macros[j], i, j, o, &dbg);
      CHECK(samePairDecision(fwd[{i, j}], withDbg));
      CHECK(dbg.pa.size() == size_t(withDbg.matches));
    }
  // 2. these decisions equal what the (parallel) pipeline recorded; loop removal may only add a reason, never accept a pair
  for (auto& p : s.pairs) {
    const PairResult& q = fwd[{p.a, p.b}];
    CHECK(p.matches == q.matches && p.inliers == q.inliers && p.rms == q.rms);
    if (p.reason.rfind("loop_inconsistent", 0) != 0) CHECK(p.accepted == q.accepted && p.reason == q.reason);
    else CHECK(q.accepted);
  }
  // 3. writing the diagnostics changes nothing in the session
  std::vector<PairResult> before = s.pairs;
  size_t skippedBefore = s.skipped.size();
  DiagnosticsResult r = writePairDiagnostics(s, o.outputDir);
  CHECK(fs::exists(r.jsonPath));
  CHECK(s.pairs.size() == before.size() && s.skipped.size() == skippedBefore);
  for (size_t i = 0; i < before.size(); ++i) CHECK(samePairDecision(before[i], s.pairs[i]) && before[i].alignRms == s.pairs[i].alignRms && before[i].loopStatus == s.pairs[i].loopStatus);
  // 4. accepted pairs are never added by the diagnostics: the JSON lists exactly the pipeline's accepted pairs
  int acc = 0;
  for (auto& p : s.pairs) acc += p.accepted;
  CHECK(int(countOf(readAll(r.jsonPath), "\"status\": \"accepted\"")) == acc);
  fs::remove_all(d.root);
  return 0;
}

int main(int argc, char** argv) {
  std::string t = argc > 1 ? argv[1] : "all";
  try {
    int rc = 0;
    if (t == "unit_math" || t == "all") rc |= test_unit_math();
    if (t == "alignment_roi" || t == "all") rc |= test_alignment_roi();
    if (t == "tiles_vs_single" || t == "all") rc |= test_tiles_vs_single();
    if (t == "memory_limits" || t == "all") rc |= test_memory_limits();
    if (t == "pair_diagnostics" || t == "all") rc |= test_pair_diagnostics();
    if (t == "pair_diagnostics_accounting" || t == "all") rc |= test_pair_diagnostics_accounting();
    if (t == "pair_diagnostics_errors" || t == "all") rc |= test_pair_diagnostics_errors();
    if (t == "pair_diagnostics_preservation" || t == "all") rc |= test_pair_diagnostics_preservation();
    std::cout << (rc ? "FAILED" : "PASSED") << " (" << t << ")\n";
    return rc;
  } catch (const std::exception& e) {
    std::cerr << "exception: " << e.what() << "\n";
    return 1;
  }
}
