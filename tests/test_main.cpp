// CTest cases. Everything runs on synthetic data generated here (no real photos, no downloads).
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>
#include <unistd.h>
#include "ocr.hpp"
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

// ---------------------------------------------------------------------------------------------
// Cross-group consensus diagnostics (MM-009): deterministic synthetic tests, no feature matching needed.

// Hand-built session: `groups` groups of two images (2000x1000 px). Image 2g sits at the group origin, image 2g+1 is
// shifted by (1500,0) inside the group frame (G maps macro px -> group mosaic px).
static Session makeGroupSession(int groups) {
  Session s;
  s.align.n = groups * 2;
  s.align.comps.assign(groups, {});
  s.align.compOf.assign(groups * 2, 0);
  for (int g = 0; g < groups; ++g)
    for (int k = 0; k < 2; ++k) {
      int i = 2 * g + k;
      MacroInfo m;
      m.name = "img" + std::to_string(i) + ".png"; m.path = m.name; m.width = 2000; m.height = 1000;
      s.macros.push_back(m);
      s.align.compOf[i] = g; s.align.comps[g].push_back(i);
      s.align.G.push_back(k == 0 ? identity() : translation(1500, 0));
    }
  s.compMap.assign(groups, CompPlacement());
  return s;
}

// A rejected cross-group pair whose model implies that group `gb` sits at `Hgt` (gb mosaic px -> ga mosaic px).
static PairResult makeCandidate(const Session& s, int a, int b, const Aff& Hgt, const std::string& reason, int inliers, double spread = 0.1) {
  PairResult r;
  r.a = a; r.b = b; r.accepted = false; r.hasModel = true; r.reason = reason; r.inliers = inliers; r.matches = inliers * 3;
  r.inlierRatio = 0.3; r.dSpread = spread; r.dOverlap = 0.2; r.scale = 1; r.rotDeg = 0; r.rms = 0.5; r.workScale = 1;
  r.T_ab = mul(inv(s.align.G[a]), mul(Hgt, s.align.G[b]));   // so that G[a] * T * G[b]^-1 == Hgt
  return r;
}

static std::vector<cv::Point2f> pts(std::initializer_list<float> xs, float y) {
  std::vector<cv::Point2f> v;
  for (float x : xs) v.push_back({x, y});
  return v;
}

static const GroupPairConsensus* findGP(const GroupConsensusReport& r, int ga, int gb) {
  for (auto& g : r.groupPairs) if (g.ga == ga && g.gb == gb) return &g;
  return nullptr;
}

static int test_group_consensus_logic() {
  Session s = makeGroupSession(12);
  const Aff base = translation(0, 900);
  // (0,1): three agreeing candidates, two of them with disjoint evidence -> consensus_independent
  s.pairs.push_back(makeCandidate(s, 0, 2, base, "inliers_poorly_spread", 25));
  s.pairs.push_back(makeCandidate(s, 1, 3, mul(translation(6, -4), base), "inliers_poorly_spread", 24));
  s.pairs.push_back(makeCandidate(s, 1, 2, mul(translation(-5, 5), base), "too_few_inliers", 11));
  // (2,3): two agreeing candidates reusing the same keypoints -> consensus_dependent
  s.pairs.push_back(makeCandidate(s, 4, 6, base, "inliers_poorly_spread", 20));
  s.pairs.push_back(makeCandidate(s, 4, 7, base, "inliers_poorly_spread", 18));
  // (4,5): two candidates 600 px apart -> contradictory
  s.pairs.push_back(makeCandidate(s, 8, 10, base, "inliers_poorly_spread", 30));
  s.pairs.push_back(makeCandidate(s, 9, 11, mul(translation(600, 0), base), "inliers_poorly_spread", 29));
  // (6,7): two candidates 100 px apart (between the bins) -> unresolved
  s.pairs.push_back(makeCandidate(s, 12, 14, base, "inliers_poorly_spread", 22));
  s.pairs.push_back(makeCandidate(s, 13, 15, mul(translation(100, 0), base), "inliers_poorly_spread", 21));
  // (8,9): single candidate
  s.pairs.push_back(makeCandidate(s, 16, 18, base, "too_few_inliers", 9));
  // (10,11): two agreeing independent candidates plus one contradicting outsider
  s.pairs.push_back(makeCandidate(s, 20, 22, base, "inliers_poorly_spread", 26));
  s.pairs.push_back(makeCandidate(s, 21, 23, base, "inliers_poorly_spread", 25));
  s.pairs.push_back(makeCandidate(s, 20, 23, mul(translation(0, 700), base), "inliers_poorly_spread", 19));
  // (0,2): only excluded pairs -> no_eligible_candidates
  { PairResult r = makeCandidate(s, 0, 4, base, "scale_out_of_range", 30); s.pairs.push_back(r); }
  { PairResult r = makeCandidate(s, 1, 5, base, "too_few_inliers", 5); s.pairs.push_back(r); }
  { PairResult r = makeCandidate(s, 0, 5, base, "ransac_failed", 0); r.hasModel = false; s.pairs.push_back(r); }
  // (everything else stays "not examined")

  // evidence: image-local inlier keypoints, keyed by the (a,b) pair
  EvidenceFn ev = [](const Session&, int a, int b, std::vector<cv::Point2f>& pa, std::vector<cv::Point2f>& pb) {
    if (a == 4 && b == 6) { pa = pts({10, 20, 30}, 5); pb = pts({100, 110, 120}, 7); return true; }
    if (a == 4 && b == 7) { pa = pts({10, 20, 30}, 5); pb = pts({500, 510, 520}, 7); return true; }   // same keypoints in image 4
    if (a == 1 && b == 2) { pa = pts({700, 710}, 9); pb = pts({800, 810}, 9); return true; }
    if (a == 1 && b == 3) { pa = pts({900, 910}, 9); pb = pts({800, 810}, 9); return true; }          // image 1: distinct keypoints
    if (a == 20 && b == 23) return false;                                                               // evidence unavailable
    pa = pts({float(a), float(a) + 1}, float(b)); pb = pts({float(b), float(b) + 1}, float(a));        // unique per pair
    return true;
  };
  std::vector<PairResult> before = s.pairs;
  GroupConsensusReport r = computeGroupConsensus(s, ConsensusOptions(), ev);
  CHECK(r.referenceLength == 2000);

  const GroupPairConsensus* g01 = findGP(r, 0, 1);
  CHECK(g01 && g01->status == "consensus_independent" && g01->candidates.size() == 3);
  CHECK(g01->clusters.size() == 1 && g01->clusters[0].members.size() == 3 && g01->clusters[0].independentMembers.size() >= 2);
  CHECK(g01->reviewPriority == "high" && g01->mapCheck == "unavailable");
  bool sawSharedImage = false;
  for (auto& c : g01->comparisons) {
    CHECK(c.klass == "compatible" && c.maxPx < 60);
    if (c.sharesImage) sawSharedImage = true;
  }
  CHECK(sawSharedImage);
  // 1-2 shares image 1 with 1-3 but with distinct keypoints; 1-2 and 0-2 share image 2 (no evidence overlap by construction)
  for (auto& c : g01->comparisons) {
    const auto& A = g01->candidates[c.i]; const auto& B = g01->candidates[c.j];
    bool pair12_13 = (A.a == 1 && A.b == 2 && B.a == 1 && B.b == 3) || (A.a == 1 && A.b == 3 && B.a == 1 && B.b == 2);
    if (pair12_13) CHECK(c.independence == "shared_image_distinct_keypoints" && c.sharedKeypoints == 0);
  }

  const GroupPairConsensus* g23 = findGP(r, 2, 3);
  CHECK(g23 && g23->status == "consensus_dependent" && g23->clusters[0].independentMembers.size() == 1);
  bool dep = false;
  for (auto& c : g23->comparisons) if (c.independence == "shared_keypoints" && c.sharedKeypoints == 3) dep = true;
  CHECK(dep && g23->reviewPriority == "medium");

  const GroupPairConsensus* g45 = findGP(r, 4, 5);
  CHECK(g45 && g45->status == "contradictory" && g45->repetitionRisk == "elevated" && g45->clusters.size() == 2);
  CHECK(g45->comparisons.size() == 1 && g45->comparisons[0].klass == "contradictory" && g45->reviewPriority == "low");

  const GroupPairConsensus* g67 = findGP(r, 6, 7);
  CHECK(g67 && g67->status == "unresolved" && g67->comparisons[0].klass == "near" && g67->clusters.size() == 2);

  const GroupPairConsensus* g89 = findGP(r, 8, 9);
  CHECK(g89 && g89->status == "single_candidate" && g89->candidates.size() == 1 && g89->clusters.size() == 1);

  const GroupPairConsensus* g1011 = findGP(r, 10, 11);
  CHECK(g1011 && g1011->status == "consensus_with_contradictions" && g1011->reviewPriority == "medium");
  bool unknown = false;
  for (auto& c : g1011->comparisons) if (c.independence == "unknown") unknown = true;   // evidence for 20-23 was unavailable
  CHECK(unknown);

  const GroupPairConsensus* g02 = findGP(r, 0, 2);   // groups 0 and 2: pairs 0-4 (scale), 1-5 (few inliers), 0-5 (no model)
  CHECK(g02 && g02->status == "no_eligible_candidates" && g02->candidates.empty());
  CHECK(g02->implausibleGeometry == 1 && g02->belowMinInliers == 1 && g02->noModel == 1 && g02->crossGroupPairs == 4 && g02->notExamined == 1);

  // the session is untouched: nothing accepted, no group changed
  CHECK(s.pairs.size() == before.size());
  for (size_t i = 0; i < before.size(); ++i) CHECK(samePairDecision(before[i], s.pairs[i]) && !s.pairs[i].accepted);
  CHECK(s.align.comps.size() == 12 && s.align.compOf[2] == 1);

  // determinism and JSON content
  std::string j1 = groupConsensusJson(s, r), j2 = groupConsensusJson(s, computeGroupConsensus(s, ConsensusOptions(), ev));
  CHECK(j1 == j2);
  CHECK(j1.find("\"status\": \"consensus_independent\"") != std::string::npos);
  CHECK(j1.find("No pair was accepted") != std::string::npos);
  CHECK(countOf(j1, "\"status\": \"contradictory\"") == 1 && countOf(j1, "\"status\": \"single_candidate\"") == 1);

  // a tighter compatibility bin changes only labels (here 6 px noise is still below 0.5% of 2000)
  ConsensusOptions tight; tight.compatibleFrac = 0.005;
  GroupConsensusReport rt = computeGroupConsensus(s, tight, ev);
  CHECK(findGP(rt, 0, 1) && findGP(rt, 0, 1)->status == "consensus_independent");
  return 0;
}

static int test_group_consensus_map() {
  Session s = makeGroupSession(2);
  // group 0 is placed on the map (identity, 1 map px per mosaic px); group 1 only has an unplaced direct match
  s.compMap[0].localized = true; s.compMap[0].H = identity(); s.compMap[0].support = 2;
  s.macros[2].mapLocalized = true; s.macros[2].mapInliers = 26; s.macros[2].toMap = translation(0, 905);   // group 1 origin at (0,905) on the map
  s.pairs.push_back(makeCandidate(s, 0, 2, translation(0, 900), "inliers_poorly_spread", 25));    // 5 px from the map-implied placement
  s.pairs.push_back(makeCandidate(s, 1, 3, translation(0, 900), "inliers_poorly_spread", 24));
  EvidenceFn ev = [](const Session&, int a, int b, std::vector<cv::Point2f>& pa, std::vector<cv::Point2f>& pb) {
    pa = pts({float(a), float(a) + 1}, float(b)); pb = pts({float(b), float(b) + 1}, float(a)); return true; };
  GroupConsensusReport r = computeGroupConsensus(s, ConsensusOptions(), ev);
  const GroupPairConsensus* g = findGP(r, 0, 1);
  CHECK(g && g->status == "consensus_independent" && g->mapCheck == "consistent");
  for (auto& c : g->candidates) CHECK(c.mapAvailable && c.mapDisagreementPx < 10);
  // same candidates, but the map says group 1 is far away -> map_inconsistent, priority drops to medium
  s.macros[2].toMap = translation(1500, 905);
  GroupConsensusReport r2 = computeGroupConsensus(s, ConsensusOptions(), ev);
  const GroupPairConsensus* g2 = findGP(r2, 0, 1);
  CHECK(g2 && g2->mapCheck == "inconsistent" && g2->reviewPriority == "medium" && g2->status == "consensus_independent");
  CHECK(groupConsensusJson(s, r2).find("unplaced_direct_match") != std::string::npos);
  return 0;
}

static int test_group_consensus_output() {
  Session s = makeGroupSession(2);
  s.pairs.push_back(makeCandidate(s, 0, 2, translation(0, 900), "inliers_poorly_spread", 25));
  s.pairs.push_back(makeCandidate(s, 1, 3, translation(0, 900), "inliers_poorly_spread", 24));
  fs::path root = fs::temp_directory_path() / ("pcbmosaic_cons_" + std::to_string(getpid()));
  fs::remove_all(root); fs::create_directories(root);
  // evidence is re-derived with matchPair on the empty macros of this fake session: it is simply unavailable
  { std::ofstream(root / "afile") << "x"; }
  CHECK_THROWS(writeGroupConsensus(s, (root / "afile" / "sub").string()));          // output directory cannot be created
  fs::create_directories(root / "blocked" / "group_consensus.json");
  CHECK_THROWS(writeGroupConsensus(s, (root / "blocked").string()));                // the JSON file cannot be written
  GroupConsensusResult ok = writeGroupConsensus(s, (root / "ok" / "nested").string());
  CHECK(fs::is_regular_file(ok.jsonPath) && fs::file_size(ok.jsonPath) > 200);
  std::string txt = readAll(ok.jsonPath);
  CHECK(txt.find("\"evidence_available\": false") != std::string::npos);            // no descriptors -> evidence unavailable, reported
  CHECK(txt.find("\"independence\": \"unknown\"") != std::string::npos);
  CHECK(ok.report.groupPairs.size() == 1 && ok.report.groupPairs[0].status == "consensus_dependent");   // unknown evidence is never counted as independent
  GroupConsensusResult again = writeGroupConsensus(s, (root / "ok" / "nested").string());
  CHECK(readAll(again.jsonPath) == txt);
  // a session without groups is refused instead of producing an empty "success"
  Session empty;
  CHECK_THROWS(computeGroupConsensus(empty));
  fs::remove_all(root);
  return 0;
}

static int test_group_consensus_preservation() {
  // Real synthetic photos: split the (single) aligned group into two artificial groups, mark the true accepted pairs between
  // them as rejected candidates and check that the default evidence provider (matchPair re-run) works and nothing else changes.
  Dataset d = makeDataset("conspres");
  Options o = baseOpts(d, "conspres");
  Session real = analyze(o);
  CHECK(real.align.comps.size() == 1 && real.macros.size() >= 4);
  Session s = real;
  const int n = int(s.macros.size());
  s.align.comps.assign(2, {});
  for (int i = 0; i < n; ++i) { int g = i < 2 ? 0 : 1; s.align.compOf[i] = g; s.align.comps[g].push_back(i); }
  s.compMap.assign(2, CompPlacement());
  int cross = 0;
  for (auto& p : s.pairs)
    if (s.align.compOf[p.a] != s.align.compOf[p.b] && p.accepted && p.hasModel) { p.accepted = false; p.reason = "inliers_poorly_spread"; ++cross; }
  CHECK(cross >= 3);
  std::vector<PairResult> before = s.pairs;
  std::vector<Aff> gBefore = s.align.G;
  GroupConsensusReport r = computeGroupConsensus(s);
  const GroupPairConsensus* g = findGP(r, 0, 1);
  CHECK(g && int(g->candidates.size()) == cross);
  for (auto& c : g->candidates) CHECK(c.evidence && c.evidenceCount >= 8);          // real RANSAC inliers were retrieved
  // all candidates come from the same global frame, so they imply (almost) the identity and must agree
  for (auto& c : g->comparisons) CHECK(c.klass == "compatible");
  CHECK(g->status == "consensus_independent" || g->status == "consensus_dependent");
  // nothing in the session changed
  CHECK(s.pairs.size() == before.size() && s.align.G.size() == gBefore.size());
  for (size_t i = 0; i < before.size(); ++i) CHECK(samePairDecision(before[i], s.pairs[i]));
  for (size_t i = 0; i < gBefore.size(); ++i) for (int k = 0; k < 6; ++k) CHECK(gBefore[i].val[k] == s.align.G[i].val[k]);
  // the original single-group session has no cross-group pairs at all
  CHECK(computeGroupConsensus(real).groupPairs.empty());
  fs::remove_all(d.root);
  return 0;
}

// ------------------------------------------------------------------------------- experimental group bridging (MM-014)
// Hand-built sessions over generated images: group A = left column (0,1), group B = right column (2,3). The true
// position of B in A's frame is +520 px in x. Candidate pairs and their correspondences are injected.
struct BridgeScene {
  Session s;
  std::map<std::pair<int, int>, PairDebug> ev;
  fs::path root;
  BridgeScene() = default;
  PairEvidenceFn fn() const {
    auto m = ev;
    return [m](const Session&, int a, int b) { auto it = m.find({a, b}); return it == m.end() ? PairDebug() : it->second; };
  }
  Placement place() { return buildPlacement(s.macros, s.align, s.compMap, s.opts); }
};

static const cv::Point2d kBridgeOrigin[4] = {{0, 0}, {0, 500}, {520, 0}, {520, 500}};

// shift = error added to the claimed B->A position (0 = truth). withRival adds a second consistent model.
static void addCandidate(BridgeScene& sc, int a, int b, cv::Point2d shift = {0, 0}, bool withRival = false, int inliers = 25) {
  const cv::Point2d t = kBridgeOrigin[b] - kBridgeOrigin[a] + shift;   // b px -> a px
  cv::RNG rng(1000 + a * 10 + b);
  PairDebug d;
  d.hasModel = true;
  d.T = translation(t.x, t.y);
  auto add = [&](cv::Point2d move, char inl) {
    cv::Point2f pa(float(rng.uniform(580, 700)), float(rng.uniform(160, 330)));   // clustered in the overlap
    d.pa.push_back(pa);
    d.pb.push_back(cv::Point2f(float(pa.x - move.x), float(pa.y - move.y)));
    d.inl.push_back(inl);
  };
  for (int i = 0; i < inliers; ++i) add(t, 1);
  if (withRival) for (int i = 0; i < 18; ++i) add(t + cv::Point2d(90, 0), 0);
  sc.ev[{a, b}] = d;
  for (auto& p : sc.s.pairs)
    if (p.a == a && p.b == b) {
      p.hasModel = true; p.T_ab = d.T; p.inliers = inliers; p.inlierRatio = 0.5; p.scale = 1; p.dSpread = 0.1; p.dOverlap = 0.3;
      p.reason = inliers >= 15 ? "inliers_poorly_spread (test)" : "too_few_inliers (test)";
    }
}

static BridgeScene makeBridgeScene(const std::string& tag, const cv::Mat& truth) {
  BridgeScene sc;
  sc.root = fs::temp_directory_path() / ("pcbmosaic_bridge_" + tag + "_" + std::to_string(getpid()));
  fs::remove_all(sc.root);
  fs::create_directories(sc.root);
  Session& s = sc.s;
  s.macros.resize(4);
  for (int i = 0; i < 4; ++i) {
    MacroInfo& m = s.macros[i];
    cv::Mat img = truth(cv::Rect(int(kBridgeOrigin[i].x), int(kBridgeOrigin[i].y), 760, 700)).clone();
    m.name = "b" + std::to_string(i) + ".png";
    m.path = (sc.root / m.name).string();
    cv::imwrite(m.path, img);
    m.width = 760; m.height = 700; m.thumbScale = 0.5;
    cv::resize(img, m.thumb, cv::Size(), 0.5, 0.5, cv::INTER_AREA);
  }
  for (int i = 0; i < 4; ++i)
    for (int j = i + 1; j < 4; ++j) {
      PairResult p;
      p.a = i; p.b = j;
      p.accepted = (i == 0 && j == 1) || (i == 2 && j == 3);
      if (!p.accepted) p.reason = "too_few_matches";
      s.pairs.push_back(p);
    }
  s.align.n = 4;
  s.align.compOf = {0, 0, 1, 1};
  s.align.comps = {{0, 1}, {2, 3}};
  s.align.G = {identity(), translation(0, 500), identity(), translation(0, 500)};
  s.compMap.resize(2);
  s.compMap[0].localized = true;
  s.compMap[0].H = scaling(0.25);
  s.compMap[0].note = "test";
  s.map.color = cv::Mat(360, 360, CV_8UC3, cv::Scalar(40, 40, 40));
  s.opts.outputDir = (sc.root / "out").string();
  return sc;
}

static BridgeScene validScene(const std::string& tag, const cv::Mat& truth) {
  BridgeScene sc = makeBridgeScene(tag, truth);
  addCandidate(sc, 0, 2);
  addCandidate(sc, 1, 3);
  return sc;
}

// Runs the bridge and returns the decision for G0-G1; unchanged = placement identical to the one without bridging.
static BridgeDecision bridgeOnce(BridgeScene& sc, bool& unchanged, Placement* out = nullptr) {
  const Placement before = sc.place();
  Placement pl = before;
  BridgingResult r = applyGroupBridging(sc.s, pl, sc.s.opts, sc.fn());
  unchanged = pl.placed == before.placed && pl.canvas == before.canvas;
  for (size_t i = 0; i < pl.T.size(); ++i)
    for (int k = 0; k < 6; ++k) unchanged = unchanged && pl.T[i].val[k] == before.T[i].val[k];
  if (out) *out = pl;
  return r.decisions.empty() ? BridgeDecision() : r.decisions[0];
}

static int test_group_bridging_validation() {
  const cv::Mat truth = makeTruth();
  bool same = false;
  Placement pl;
  {  // valid bridge, no map evidence for B
    BridgeScene sc = validScene("valid", truth);
    BridgeDecision d = bridgeOnce(sc, same, &pl);
    std::cout << "valid: " << d.reason << " agree " << d.agreeBlocks << " disagree " << d.disagreeBlocks << "\n";
    CHECK(d.accepted && !same && d.movedGroup == 1 && d.mapCheck == "unavailable" && d.supporters.size() == 2);
    for (int i = 0; i < 4; ++i) {
      CHECK(pl.placed[i]);
      cv::Point2d p = apply(pl.T[i], {0, 0});
      CHECK(std::hypot(p.x - kBridgeOrigin[i].x, p.y - kBridgeOrigin[i].y) < 0.5);
    }
  }
  {  // only one supporting pair
    BridgeScene sc = makeBridgeScene("single", truth);
    addCandidate(sc, 0, 2);
    BridgeDecision d = bridgeOnce(sc, same);
    CHECK(!d.accepted && same && d.reason.rfind("no_independent_consensus", 0) == 0);
  }
  {  // two agreeing pairs that share a photograph are not independent enough
    BridgeScene sc = makeBridgeScene("shared", truth);
    addCandidate(sc, 0, 2);
    addCandidate(sc, 1, 2);
    BridgeDecision d = bridgeOnce(sc, same);
    CHECK(!d.accepted && same && d.reason == "insufficient_independent_support");
  }
  {  // two weak pairs only (none reaches the pipeline's inlier floor)
    BridgeScene sc = makeBridgeScene("weak", truth);
    addCandidate(sc, 0, 2, {0, 0}, false, 11);
    addCandidate(sc, 1, 3, {0, 0}, false, 10);
    BridgeDecision d = bridgeOnce(sc, same);
    CHECK(!d.accepted && same && d.reason == "insufficient_independent_support");
  }
  {  // a third candidate contradicts the consensus
    BridgeScene sc = validScene("contra", truth);
    addCandidate(sc, 0, 3, {-220, 0});
    BridgeDecision d = bridgeOnce(sc, same);
    CHECK(!d.accepted && same && d.reason.rfind("no_independent_consensus", 0) == 0);
  }
  {  // a competing second model in a pair rejected before the pipeline's ambiguity test
    BridgeScene sc = makeBridgeScene("rival", truth);
    addCandidate(sc, 0, 2, {0, 0}, true);
    addCandidate(sc, 1, 3);
    BridgeDecision d = bridgeOnce(sc, same);
    CHECK(!d.accepted && same && d.reason == "repetitive_or_competing_model");
    CHECK(d.excluded.size() == 1 && d.excluded[0].second == "competing_second_model");
  }
  {  // a pair the pipeline already called ambiguous never supports a bridge
    BridgeScene sc = validScene("ambiguous", truth);
    for (auto& p : sc.s.pairs) if (p.a == 0 && p.b == 2) p.reason = "ambiguous_repetitive_pattern (test)";
    BridgeDecision d = bridgeOnce(sc, same);
    CHECK(!d.accepted && same && d.reason == "insufficient_independent_support");
  }
  {  // false consensus: both independent pairs agree on the same wrong shift; only image content can tell
    BridgeScene sc = makeBridgeScene("falsecons", truth);
    addCandidate(sc, 0, 2, {96, 0});
    addCandidate(sc, 1, 3, {96, 0});
    BridgeDecision d = bridgeOnce(sc, same);
    std::cout << "false consensus: " << d.reason << " agree " << d.agreeBlocks << " disagree " << d.disagreeBlocks << "\n";
    CHECK(!d.accepted && same && d.reason == "held_out_content_disagrees");
  }
  {  // periodic board: a shift by whole pitches matches as well as the truth, so nothing may be concluded
    cv::Mat cell(40, 40, CV_8UC3, cv::Scalar(40, 100, 30)), periodic;
    cv::circle(cell, {12, 14}, 7, cv::Scalar(220, 220, 220), -1);
    cv::rectangle(cell, {24, 22}, {34, 36}, cv::Scalar(20, 200, 230), -1);
    cv::repeat(cell, 33, 48, periodic);
    for (double shift : {0.0, 80.0}) {
      BridgeScene sc = makeBridgeScene("periodic", periodic);
      addCandidate(sc, 0, 2, {shift, 0});
      addCandidate(sc, 1, 3, {shift, 0});
      BridgeDecision d = bridgeOnce(sc, same);
      CHECK(!d.accepted && same && d.reason == "held_out_content_repetitive");
    }
  }
  {  // no texture away from the keypoints: missing evidence means no bridge
    BridgeScene sc = validScene("blank", cv::Mat(1300, 1920, CV_8UC3, cv::Scalar(60, 110, 30)));
    BridgeDecision d = bridgeOnce(sc, same);
    CHECK(!d.accepted && same && d.reason == "insufficient_held_out_content");
  }
  {  // no group is placed: nothing to attach to (the pipeline renders the largest group only)
    BridgeScene sc = validScene("noanchor", truth);
    sc.s.compMap[0].localized = false;
    Placement p0 = sc.place();   // falls back to the largest (first) group, so B is attached to it
    CHECK(!p0.mapValid);
    BridgeDecision d = bridgeOnce(sc, same, &pl);
    CHECK(d.accepted && !same && pl.placed[2] && pl.placed[3] && !pl.mapValid);
  }
  {  // chain A <- B <- C: C has no direct evidence to the placed group and is attached through B
    cv::Mat wide;
    cv::hconcat(truth, truth(cv::Rect(0, 0, 200, truth.rows)).clone(), wide);
    BridgeScene sc = validScene("chain", wide);
    for (int k = 0; k < 2; ++k) {
      MacroInfo m = sc.s.macros[2 + k];
      m.name = "c" + std::to_string(k) + ".png";
      m.path = (sc.root / m.name).string();
      cv::imwrite(m.path, wide(cv::Rect(1040, k * 500, 760, 700)));
      sc.s.macros.push_back(m);
      sc.s.align.G.push_back(translation(0, k * 500));
      sc.s.align.compOf.push_back(2);
    }
    sc.s.align.comps.push_back({4, 5});
    sc.s.align.n = 6;
    sc.s.compMap.resize(3);
    for (int k = 0; k < 2; ++k) {
      PairResult p;
      p.a = 2 + k; p.b = 4 + k; p.hasModel = true; p.T_ab = translation(520, 0); p.inliers = 25; p.scale = 1;
      p.reason = "inliers_poorly_spread (test)";
      sc.s.pairs.push_back(p);
      PairDebug d = sc.ev[{k, 2 + k}];   // same pattern of correspondences: 520 px horizontal neighbours
      d.T = p.T_ab;
      sc.ev[{2 + k, 4 + k}] = d;
    }
    Placement pl3 = sc.place();
    BridgingResult r = applyGroupBridging(sc.s, pl3, sc.s.opts, sc.fn());
    CHECK(r.placedBefore == 2 && r.placedAfter == 6);
    cv::Point2d p = apply(pl3.T[4], {0, 0});
    CHECK(std::hypot(p.x - 1040, p.y) < 1.0);
  }
  return 0;
}

static int test_group_bridging_map() {
  const cv::Mat truth = makeTruth();
  bool same = false;
  Placement pl;
  {  // both groups placed through the map, roughly consistent with the direct evidence: B is realigned
    BridgeScene sc = validScene("mapok", truth);
    sc.s.compMap[1].localized = true;
    sc.s.compMap[1].H = mul(scaling(0.25), translation(540, 6));
    BridgeDecision d = bridgeOnce(sc, same, &pl);
    CHECK(d.accepted && !same && d.mapCheck == "consistent" && d.movedGroup == 1);
    cv::Point2d p = apply(pl.T[2], {0, 0});
    CHECK(std::hypot(p.x - 520, p.y) < 0.5);
  }
  {  // reliable map evidence contradicts the bridge
    BridgeScene sc = validScene("mapbad", truth);
    sc.s.compMap[1].localized = true;
    sc.s.compMap[1].H = mul(scaling(0.25), translation(820, 0));
    BridgeDecision d = bridgeOnce(sc, same);
    CHECK(!d.accepted && same && d.mapCheck == "inconsistent" && d.reason == "contradicts_reliable_map");
  }
  {  // a single weak map match is reported but is not authoritative
    BridgeScene sc = validScene("mapweak", truth);
    sc.s.macros[2].mapLocalized = true;
    sc.s.macros[2].mapInliers = 12;
    sc.s.macros[2].toMap = mul(scaling(0.25), translation(900, 100));
    BridgeDecision d = bridgeOnce(sc, same);
    CHECK(d.accepted && !same && d.mapCheck == "weak_not_used" && d.mapDisagreementPx > 300);
  }
  return 0;
}

static int test_group_bridging_render() {
  const cv::Mat truth = makeTruth();
  auto render = [](BridgeScene& sc, bool flag, const std::string& out) {
    Options o = sc.s.opts;
    o.experimentalGroupBridging = flag;
    o.outputDir = (sc.root / out).string();
    return produce(sc.s, o);
  };
  auto read = [](const std::string& f) {
    std::ifstream in(f, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), {});
  };
  // NOTE: the default evidence provider re-runs matchPair, so the images need real features.
  BridgeScene sc = makeBridgeScene("render", truth);
  Options o;
  o.maxFeatures = 300;   // sparse keypoints, as on a rejected real pair: most of the overlap stays held out
  MapData none;
  for (auto& m : sc.s.macros) {
    const std::string name = m.name, path = m.path;
    m = MacroInfo();
    m.name = name; m.path = path;
    analyzeMacro(m, none, o);
  }
  for (auto& p : sc.s.pairs) {
    PairResult r = matchPair(sc.s.macros[p.a], sc.s.macros[p.b], p.a, p.b, o);
    CHECK(r.hasModel || !r.accepted);
    if (!p.accepted && r.accepted) { r.accepted = false; r.reason = "inliers_poorly_spread (forced by test)"; }
    p = r;
  }
  sc.s.align = globalAlign(sc.s.macros, sc.s.pairs, o);
  CHECK(sc.s.align.comps.size() == 2);
  sc.s.compMap.assign(2, CompPlacement());
  sc.s.compMap[sc.s.align.compOf[0]].localized = true;
  sc.s.compMap[sc.s.align.compOf[0]].H = scaling(0.25);

  RunResult off = render(sc, false, "off"), on = render(sc, true, "on");
  std::cout << "render: " << off.width << "x" << off.height << " -> " << on.width << "x" << on.height << " "
            << (on.bridging.decisions.empty() ? "no decision" : on.bridging.decisions[0].reason) << "\n";
  CHECK(on.bridging.placedBefore == 2 && on.bridging.placedAfter == 4);
  CHECK(!off.placed[2] && !off.placed[3] && on.placed[2] && on.placed[3]);
  CHECK(off.width < 800 && on.width >= 1270 && on.width <= 1290);
  CHECK(read(off.reportPath).find("experimental_group_bridging") == std::string::npos);
  CHECK(read(on.reportPath).find("experimental_group_bridging") != std::string::npos);
  cv::Mat img = cv::imread(on.files[0], cv::IMREAD_UNCHANGED);
  const cv::Point2d origin = apply(on.T[0], {0, 0});
  const cv::Rect added(900, 100, 340, 900);   // truth region covered only by the bridged images
  const cv::Rect inOut(added.x + int(std::lround(origin.x)), added.y + int(std::lround(origin.y)), added.width, added.height);
  cv::Mat bgra = img(inOut), bgr, diff;
  cv::cvtColor(bgra, bgr, cv::COLOR_BGRA2BGR);
  cv::Mat alpha;
  cv::extractChannel(bgra, alpha, 3);
  CHECK(cv::countNonZero(alpha) == added.area());
  cv::absdiff(bgr, truth(added), diff);
  cv::Scalar m = cv::mean(diff);
  CHECK((m[0] + m[1] + m[2]) / 3 < 4);

  // flag on but evidence insufficient: identical output to the default run
  for (auto& p : sc.s.pairs)
    if (!p.accepted && !(p.a == 0 && p.b == 2)) p.hasModel = false;
  RunResult fb = render(sc, true, "fallback");
  CHECK(fb.bridging.placedAfter == 2 && fb.width == off.width && fb.height == off.height);
  cv::Mat a = cv::imread(off.files[0], cv::IMREAD_UNCHANGED), b = cv::imread(fb.files[0], cv::IMREAD_UNCHANGED);
  CHECK(a.size() == b.size() && cv::norm(a, b, cv::NORM_INF) == 0);
  return 0;
}

// ------------------------------------------------------------------------------------------------ OCR (MM-016)
static int test_ocr_geometry() {
  CHECK(normalizeDegrees(0) == 0 && normalizeDegrees(360) == 0 && normalizeDegrees(-90) == 270 && normalizeDegrees(725) == 5);
  CHECK(normalizeDegrees(-1e-12) == 0);
  const std::vector<cv::Point2d> q = {{10, 20}, {50, 20}, {50, 30}, {10, 30}};
  CHECK(std::abs(readingAngle(q)) < 1e-9);
  // macro px -> output px: rotate 90 degrees clockwise on screen, scale 2, translate (100, 200)
  const Aff T = mul(translation(100, 200), mul(scaling(2), Aff(0, -1, 0, 1, 0, 0)));
  const auto p = transformPolygon(T, q);
  CHECK(std::abs(p[0].x - 60) < 1e-9 && std::abs(p[0].y - 220) < 1e-9);
  CHECK(std::abs(p[2].x - 40) < 1e-9 && std::abs(p[2].y - 300) < 1e-9);
  CHECK(std::abs(readingAngle(p) - 90) < 1e-9);

  const std::vector<std::string> set = {"", "R", "1"};
  cv::Mat probs = (cv::Mat_<float>(6, 3) << 0, .9f, 0, 0, .9f, 0, .9f, 0, 0, 0, 0, .7f, .9f, 0, 0, 0, 0, .7f);
  auto d = ctcDecode(probs, set);
  CHECK(d.first == "R11" && std::abs(d.second - (0.9 + 0.7 + 0.7) / 3) < 1e-6);
  CHECK_THROWS(ctcDecode(probs, {"", "R"}));
  return 0;
}

// Fake models: the detector reports bright pixels; the recogniser is confident only for an upright crop of a label
// whose left end is red. This exercises boxes, crop geometry and the orientation choice without any model file.
static OcrModels fakeOcr() {
  OcrModels m;
  m.charset = {"", "R", "1"};
  m.detect = [](const cv::Mat& b) {
    cv::Mat prob(b.size[2], b.size[3], CV_32F);
    for (int y = 0; y < prob.rows; ++y)
      for (int x = 0; x < prob.cols; ++x)
        prob.at<float>(y, x) = b.ptr<float>(0, 2, y)[x] > 0.5f ? 0.95f : 0.f;   // red channel
    return prob;
  };
  m.recognize = [](const cv::Mat& b) {
    const int W = b.size[3];
    int used = W;   // zero padding on the right
    while (used > 1 && b.ptr<float>(0, 2, 24)[used - 1] == 0.f) --used;
    auto green = [&](int x) { return b.ptr<float>(0, 1, 24)[x]; };
    const bool upright = green(used / 6) < 0 && green(used * 5 / 6) > 0;
    cv::Mat p = cv::Mat::zeros(3, 3, CV_32F);
    p.at<float>(0, 1) = p.at<float>(2, 2) = upright ? 0.99f : 0.6f;
    p.at<float>(1, 0) = 1;
    return p;
  };
  return m;
}

static int test_ocr_pipeline() {
  for (double angle : {0.0, 90.0, 180.0, 270.0, 30.0}) {
    cv::Mat img = cv::Mat::zeros(800, 1000, CV_8UC3);
    const double r = angle * CV_PI / 180;
    const cv::Point2d c(420, 390), d(std::cos(r), std::sin(r)), n(-std::sin(r), std::cos(r));
    auto part = [&](double from, double to, cv::Scalar colour) {
      std::vector<cv::Point> p;
      for (auto v : {c + d * from - n * 25, c + d * to - n * 25, c + d * to + n * 25, c + d * from + n * 25}) p.emplace_back(v);
      cv::fillConvexPoly(img, p, colour);
    };
    part(-100, 0, {0, 0, 255});       // left half red
    part(0, 100, {255, 255, 255});    // right half white
    const auto texts = recognizeImage(img, fakeOcr());
    CHECK(texts.size() == 1);
    const OcrText& t = texts[0];
    std::cout << "angle " << angle << " -> " << t.angle << " conf " << t.confidence << "\n";
    CHECK(t.text == "R1" && t.confidence > 0.95 && t.polygon.size() == 4);
    CHECK(std::min(std::abs(t.angle - angle), 360 - std::abs(t.angle - angle)) < 2);
    CHECK(std::abs(std::remainder(readingAngle(t.polygon) - t.angle, 360.0)) < 1e-6);
    cv::Point2d centre(0, 0);
    for (auto& p : t.polygon) {
      CHECK(p.x >= 0 && p.y >= 0 && p.x < img.cols && p.y < img.rows);
      centre += p * 0.25;
    }
    CHECK(std::hypot(centre.x - c.x, centre.y - c.y) < 4);
    CHECK(cv::contourArea(std::vector<cv::Point2f>(t.polygon.begin(), t.polygon.end())) > 200 * 50);
  }
  CHECK(recognizeImage(cv::Mat::zeros(800, 1000, CV_8UC3), fakeOcr()).empty());
  return 0;
}

static int test_ocr_json() {
  BridgeScene sc = validScene("ocrjson", makeTruth());
  Options o = sc.s.opts;
  RunResult r = produce(sc.s, o);
  auto read = [](const std::string& f) {
    std::ifstream in(f, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), {});
  };
  const std::string mosaic = read(r.files[0]), report = read(r.reportPath);
  std::vector<OcrImage> images(2);
  images[0].name = "a.png"; images[0].placed = true; images[0].T = translation(400, 300);
  images[0].texts = {{"R\"1\\25", 0.5, 0, {{10, 20}, {50, 20}, {50, 30}, {10, 30}}}};
  images[1] = images[0]; images[1].name = "b.png"; images[1].placed = false;
  const std::string path = writeOcrJson(o.outputDir, images, 1000, 800);
  std::string parsable = read(path);   // cv::FileStorage cannot parse JSON null
  for (size_t at; (at = parsable.find(": null")) != std::string::npos;) parsable.replace(at, 6, ": 0");
  cv::FileStorage fsr(parsable, cv::FileStorage::READ | cv::FileStorage::MEMORY);
  CHECK(fsr.isOpened());
  cv::FileNode t = fsr["texts"];
  CHECK(t.size() == 2 && int(t[0]["macro_id"]) == 0 && int(t[1]["macro_id"]) == 1);
  CHECK(double(t[0]["mosaic_polygon"][0][0]) == 410 && double(t[0]["mosaic_polygon"][0][1]) == 320);
  CHECK(double(t[0]["polygon"][2][0]) == 50);
  const std::string json = read(path);
  CHECK(json.find("\"mosaic_polygon\": null") != std::string::npos && json.find("R\\\"1\\\\25") != std::string::npos);
  CHECK(read(r.files[0]) == mosaic && read(r.reportPath) == report);   // OCR output touches nothing else
  CHECK_THROWS(writeOcrJson((sc.root / "missing" / "dir").string(), images, 1, 1));
  if (!ocrAvailable()) CHECK_THROWS(loadOcrModels(sc.root.string()));
  return 0;
}

// Optional integration test with the real models on rendered labels.
static int test_ocr_models() {
  const char* dir = std::getenv("PCB_OCR_MODELS");
  if (!ocrAvailable() || !dir || !*dir) {
    std::cout << "SKIPPED: needs PCB_WITH_OCR=ON and PCB_OCR_MODELS\n";
    std::exit(77);
  }
  CHECK_THROWS(loadOcrModels("/nonexistent"));
  const OcrModels m = loadOcrModels(dir);
  const char* labels[] = {"R125", "C20", "U3", "J1"};
  for (int quarter = 0; quarter < 4; ++quarter) {
    cv::Mat img(800, 800, CV_8UC3, cv::Scalar(40, 100, 30));
    for (int k = 0; k < 4; ++k)
      cv::putText(img, labels[k], cv::Point(120 + (k % 2) * 360, 220 + (k / 2) * 360), cv::FONT_HERSHEY_SIMPLEX, 1.6,
                  cv::Scalar(235, 235, 235), 3, cv::LINE_AA);
    if (quarter) cv::rotate(img, img, quarter - 1);   // 90 cw, 180, 90 ccw
    const auto texts = recognizeImage(img, m);
    int found = 0;
    for (const char* l : labels)
      for (const auto& t : texts)
        if (t.text == l && std::abs(std::remainder(t.angle - 90.0 * quarter, 360.0)) < 5) { ++found; break; }
    std::cout << "rotation " << 90 * quarter << ": " << found << "/4 labels with correct angle;";
    for (auto& t : texts) std::cout << " " << t.text << "@" << std::lround(t.angle);
    std::cout << "\n";
    CHECK(found >= 3);
  }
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
    if (t == "group_consensus_logic" || t == "all") rc |= test_group_consensus_logic();
    if (t == "group_consensus_map" || t == "all") rc |= test_group_consensus_map();
    if (t == "group_consensus_output" || t == "all") rc |= test_group_consensus_output();
    if (t == "group_consensus_preservation" || t == "all") rc |= test_group_consensus_preservation();
    if (t == "group_bridging_validation" || t == "all") rc |= test_group_bridging_validation();
    if (t == "group_bridging_map" || t == "all") rc |= test_group_bridging_map();
    if (t == "group_bridging_render" || t == "all") rc |= test_group_bridging_render();
    if (t == "ocr_geometry" || t == "all") rc |= test_ocr_geometry();
    if (t == "ocr_pipeline" || t == "all") rc |= test_ocr_pipeline();
    if (t == "ocr_json" || t == "all") rc |= test_ocr_json();
    if (t == "ocr_models" || t == "all") rc |= test_ocr_models();
    std::cout << (rc ? "FAILED" : "PASSED") << " (" << t << ")\n";
    return rc;
  } catch (const std::exception& e) {
    std::cerr << "exception: " << e.what() << "\n";
    return 1;
  }
}
