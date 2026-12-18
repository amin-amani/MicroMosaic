// Pair-matching diagnostics: explains, for every possible pair, what happened and why. Read-only: it never
// changes thresholds or decisions of the pipeline (it only re-runs matchPair for pairs the pipeline did not examine).
#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <stdexcept>
#include <system_error>
#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>
#include "json.hpp"
#include "pipeline.hpp"

namespace fs = std::filesystem;
namespace pcb {
namespace {

struct Row {
  int a = 0, b = 0;
  bool examined = false;
  PairResult r;
  std::string status;   // accepted | rejected | ambiguous | not_examined
  std::string code;     // exact reason code
  std::string detail;   // numbers behind the reason
  std::string before;   // pairwise result before global adjustment (accepted/rejected/not_examined)
  std::string diagOutcome;  // only for not_examined pairs: what matching would have said
};

std::string codeOf(const std::string& reason) {
  auto p = reason.find(' ');
  return p == std::string::npos ? reason : reason.substr(0, p);
}

std::string fmt(const char* f, double a = 0, double b = 0, double c = 0, double d = 0, double e = 0) {
  char buf[600];
  std::snprintf(buf, sizeof buf, f, a, b, c, d, e);
  return buf;
}

std::string explain(const Row& w, const std::string& na, const std::string& nb) {
  const PairResult& r = w.r;
  std::string head = na + " vs " + nb + ": ";
  if (w.code == "inliers_poorly_spread")
    return head + fmt("%.0f inliers (ratio %.2f, rms %.2f work px) agree on one similarity, but they cover only %.1f%% of the %.0f%% overlap, i.e. they are clustered "
                      "(typically on one component/silkscreen text inside a texture-poor green overlap). The transform is then poorly constrained and "
                      "could be wrong in rotation/scale, so the pair is rejected rather than trusted.",
                      r.inliers, r.inlierRatio, r.rms * r.workScale, 100 * r.dSpread, 100 * r.dOverlap);
  if (w.code == "ambiguous_repetitive_pattern")
    return head + fmt("the best model has %.0f inliers but a second, clearly different model has %.0f: the overlap contains repeated structure (via/pad grids) "
                      "that supports more than one alignment, so the true shift cannot be identified from this pair alone.",
                      r.inliers, r.secondInliers);
  if (w.code == "loop_inconsistent")
    return head + "the pair passed every pairwise test but contradicts the other pairs around a loop of the overlap graph (large residual after global adjustment), "
                  "which is the signature of a wrong match on repeated structure.";
  if (w.code == "too_few_inliers" || w.code == "low_inlier_ratio")
    return head + fmt("%.0f mutual matches produced only %.0f consistent inliers (ratio %.2f): the pair shares little matchable texture; the model found is probably "
                      "chance alignment (estimated overlap %.0f%%).", r.matches, r.inliers, r.inlierRatio, 100 * r.dOverlap);
  if (w.code == "high_reprojection_error")
    return head + fmt("inliers do not fit a rigid similarity tightly (rms %.2f work px): oblique view/perspective or lens distortion between the shots.", r.rms * r.workScale);
  if (w.code == "overlap_too_small")
    return head + fmt("the model implies only %.1f%% overlap (< 3%%).", 100 * r.dOverlap);
  if (w.code == "too_few_matches")
    return head + fmt("only %.0f mutual ratio-test matches (< 15): almost no shared texture.", r.matches);
  if (w.code == "rotation_out_of_range" || w.code == "scale_out_of_range")
    return head + "the best model has an implausible rotation/scale for same-orientation shots, so it is a false match on look-alike structure.";
  return head + w.detail;
}

cv::Scalar colorOf(const std::string& st) {
  if (st == "accepted") return cv::Scalar(70, 175, 60);
  if (st == "ambiguous") return cv::Scalar(0, 215, 245);
  if (st == "rejected") return cv::Scalar(60, 60, 220);
  return cv::Scalar(165, 165, 165);
}

void putOutlined(cv::Mat& img, const std::string& t, cv::Point p, double sc, cv::Scalar col, int th = 1) {
  cv::putText(img, t, p, cv::FONT_HERSHEY_SIMPLEX, sc, cv::Scalar(0, 0, 0), th + 3, cv::LINE_AA);
  cv::putText(img, t, p, cv::FONT_HERSHEY_SIMPLEX, sc, col, th, cv::LINE_AA);
}

// Output helpers: every write is checked, a failure is reported as an exception (same convention as pipeline.cpp:
// std::runtime_error("cannot write <file>")), and nothing claims success for a file that was not written.
void writeImageChecked(const std::string& path, const cv::Mat& img, const std::vector<int>& params = {}) {
  bool ok = false;
  try { ok = cv::imwrite(path, img, params); }
  catch (const cv::Exception& e) { throw std::runtime_error("cannot write " + path + ": " + e.what()); }
  if (!ok) throw std::runtime_error("cannot write " + path);
}

void writeTextChecked(const std::string& path, const std::string& text) {
  std::ofstream f(path, std::ios::binary | std::ios::trunc);
  if (!f) throw std::runtime_error("cannot open " + path + " for writing");
  f << text;
  f.flush();
  f.close();
  if (f.fail()) {
    std::error_code ec;
    fs::remove(path, ec);  // do not leave a truncated JSON behind
    throw std::runtime_error("cannot write " + path);
  }
}

}  // namespace

DiagnosticsResult writePairDiagnostics(const Session& s, const std::string& outDir) {
  {
    std::error_code ec;
    fs::create_directories(outDir, ec);
    if (ec || !fs::is_directory(outDir))
      throw std::runtime_error("cannot create output directory " + outDir + (ec ? ": " + ec.message() : ""));
  }
  const auto& M = s.macros;
  const int n = int(M.size());
  std::map<std::pair<int, int>, const PairResult*> examined;
  for (auto& p : s.pairs) examined[{std::min(p.a, p.b), std::max(p.a, p.b)}] = &p;
  std::map<std::pair<int, int>, const SkippedPair*> skipped;
  for (auto& k : s.skipped) skipped[{k.a, k.b}] = &k;

  std::vector<Row> rows;
  for (int i = 0; i < n; ++i)
    for (int j = i + 1; j < n; ++j) {
      Row w;
      w.a = i; w.b = j;
      auto it = examined.find({i, j});
      if (it != examined.end()) {
        w.examined = true; w.r = *it->second;
        if (w.r.accepted) { w.status = "accepted"; w.code = "accepted"; w.before = "accepted"; w.detail = "loop check: " + w.r.loopStatus; }
        else {
          w.code = codeOf(w.r.reason);
          bool loop = w.code == "loop_inconsistent";
          w.before = loop ? "accepted" : "rejected";
          w.status = (loop || w.code == "ambiguous_repetitive_pattern") ? "ambiguous" : "rejected";
          w.detail = loop ? w.r.reason : w.r.detail;
        }
      } else {
        auto sk = skipped.find({i, j});
        w.status = "not_examined"; w.before = "not_examined";
        w.code = sk != skipped.end() ? "skipped_by_map_prefilter" : "not_in_candidate_list";
        w.detail = sk != skipped.end()
                       ? fmt("both images localised on the map; footprint-centre distance %.0f map px > limit %.0f (= 1.25 * (r_a + r_b))", sk->second->centreDistance, sk->second->limit)
                       : "not matched by the pipeline";
        // diagnostic only: what would matching have said? (does not affect the pipeline)
        w.r = matchPair(M[i], M[j], i, j, s.opts);
        w.diagOutcome = w.r.accepted ? "would pass the pairwise tests" : codeOf(w.r.reason) + " (" + w.r.detail + ")";
      }
      rows.push_back(w);
    }

  // ---------------- counts
  std::map<std::string, int> cnt, cntStatus;
  for (auto& w : rows) { cnt[w.code]++; cntStatus[w.status]++; }
  DiagnosticsResult R;
  for (auto& kv : cntStatus) R.reasonCounts.emplace_back("status:" + kv.first, kv.second);
  std::vector<std::pair<std::string, int>> byCode(cnt.begin(), cnt.end());
  std::sort(byCode.begin(), byCode.end(), [](auto& x, auto& y) { return x.second > y.second; });
  for (auto& kv : byCode) R.reasonCounts.emplace_back(kv.first, kv.second);

  // ---------------- promising rejected pairs (best model that is geometrically plausible, ranked by inliers)
  std::vector<const Row*> prom;
  for (auto& w : rows)
    if (w.examined && !w.r.accepted && w.r.hasModel && w.code != "scale_out_of_range" && w.code != "rotation_out_of_range") prom.push_back(&w);
  std::sort(prom.begin(), prom.end(), [](const Row* x, const Row* y) {
    return x->r.inliers != y->r.inliers ? x->r.inliers > y->r.inliers : x->r.dSpread > y->r.dSpread;
  });
  if (prom.size() > 5) prom.resize(5);

  // ---------------- correspondence images
  for (auto* w : prom) {
    PairDebug dbg;
    PairResult r = matchPair(M[w->a], M[w->b], w->a, w->b, s.opts, &dbg);
    cv::Mat ia = loadColor(M[w->a].path), ib = loadColor(M[w->b].path);
    const int W = 1200;
    double sa = double(W) / ia.cols, sb = double(W) / ib.cols;
    cv::Mat ra, rb;
    cv::resize(ia, ra, cv::Size(), sa, sa, cv::INTER_AREA);
    cv::resize(ib, rb, cv::Size(), sb, sb, cv::INTER_AREA);
    const int top = 74, gap = 16;
    cv::Mat canvas(top + ra.rows + gap + rb.rows, W, CV_8UC3, cv::Scalar(30, 30, 30));
    ra.copyTo(canvas(cv::Rect(0, top, W, ra.rows)));
    rb.copyTo(canvas(cv::Rect(0, top + ra.rows + gap, W, rb.rows)));
    int oy = top + ra.rows + gap;
    int drawnIn = 0, drawnOut = 0;
    for (size_t k = 0; k < dbg.pa.size(); ++k) {
      bool in = k < dbg.inl.size() && dbg.inl[k];
      if (in ? drawnIn >= 250 : drawnOut >= 120) continue;
      (in ? drawnIn : drawnOut)++;
      cv::Point p(int(dbg.pa[k].x * sa), top + int(dbg.pa[k].y * sa)), q(int(dbg.pb[k].x * sb), oy + int(dbg.pb[k].y * sb));
      cv::Scalar c = in ? cv::Scalar(60, 220, 60) : cv::Scalar(60, 60, 230);
      cv::line(canvas, p, q, c, 1, cv::LINE_AA);
      cv::circle(canvas, p, 3, c, -1, cv::LINE_AA);
      cv::circle(canvas, q, 3, c, -1, cv::LINE_AA);
    }
    if (dbg.hasModel) {  // outline of image B as placed by the estimated model, drawn in A
      auto fp = footprint(dbg.T, M[w->b].width, M[w->b].height);
      std::vector<cv::Point> poly;
      for (auto& p : fp) poly.emplace_back(int(p.x * sa), top + int(p.y * sa));
      cv::polylines(canvas, poly, true, cv::Scalar(0, 215, 245), 2, cv::LINE_AA);
    }
    putOutlined(canvas, "#" + std::to_string(w->a) + " " + M[w->a].name + "   (top)   vs   #" + std::to_string(w->b) + " " + M[w->b].name + "   (bottom)", cv::Point(10, 24), 0.6, cv::Scalar(255, 255, 255), 1);
    putOutlined(canvas, w->code + ": " + fmt("%.0f mutual, %.0f inliers (green), outliers red; overlap %.0f%%, spread %.1f%%; yellow = model outline of bottom image on top", r.matches, r.inliers, 100 * r.dOverlap, 100 * r.dSpread), cv::Point(10, 56), 0.5, cv::Scalar(0, 215, 245), 1);
    std::string path = (fs::path(outDir) / ("correspondences_" + std::to_string(w->a) + "_" + std::to_string(w->b) + ".jpg")).string();
    writeImageChecked(path, canvas, {cv::IMWRITE_JPEG_QUALITY, 88});
    R.correspondencePaths.push_back(path);
  }

  // ---------------- pair matrix
  {
    const int cell = 46, left = 70, topM = 70, legend = 90;
    cv::Mat img(topM + n * cell + legend, left + n * cell + 20, CV_8UC3, cv::Scalar(255, 255, 255));
    for (int i = 0; i < n; ++i) {
      std::string t = std::to_string(i);
      cv::putText(img, t, cv::Point(left + i * cell + 12, topM - 12), cv::FONT_HERSHEY_SIMPLEX, 0.5, cv::Scalar(0, 0, 0), 1, cv::LINE_AA);
      cv::putText(img, t, cv::Point(left - 30, topM + i * cell + 28), cv::FONT_HERSHEY_SIMPLEX, 0.5, cv::Scalar(0, 0, 0), 1, cv::LINE_AA);
    }
    for (int i = 0; i < n; ++i)
      for (int j = 0; j < n; ++j) {
        cv::Rect r(left + j * cell, topM + i * cell, cell, cell);
        if (i == j) { cv::rectangle(img, r, cv::Scalar(60, 60, 60), -1); continue; }
        const Row* w = nullptr;
        for (auto& x : rows) if (x.a == std::min(i, j) && x.b == std::max(i, j)) { w = &x; break; }
        cv::rectangle(img, r, colorOf(w->status), -1);
        cv::rectangle(img, r, cv::Scalar(255, 255, 255), 2);
        if (w->r.hasModel) cv::putText(img, std::to_string(w->r.inliers), cv::Point(r.x + 5, r.y + 28), cv::FONT_HERSHEY_SIMPLEX, 0.38, cv::Scalar(0, 0, 0), 1, cv::LINE_AA);
      }
    cv::putText(img, "Pair matrix (cell text = RANSAC inliers when a model exists)", cv::Point(10, 24), cv::FONT_HERSHEY_SIMPLEX, 0.55, cv::Scalar(0, 0, 0), 1, cv::LINE_AA);
    const char* names[4] = {"accepted", "ambiguous (repetitive / loop-inconsistent)", "rejected", "not examined"};
    const char* keys[4] = {"accepted", "ambiguous", "rejected", "not_examined"};
    for (int k = 0; k < 4; ++k) {
      int y = topM + n * cell + 18 + k * 18;
      cv::rectangle(img, cv::Rect(left, y - 12, 14, 14), colorOf(keys[k]), -1);
      cv::putText(img, std::string(names[k]) + ": " + std::to_string(cntStatus[keys[k]]), cv::Point(left + 22, y), cv::FONT_HERSHEY_SIMPLEX, 0.45, cv::Scalar(0, 0, 0), 1, cv::LINE_AA);
    }
    R.matrixPath = (fs::path(outDir) / "pair_matrix.png").string();
    writeImageChecked(R.matrixPath, img);
  }

  // ---------------- contact sheet
  {
    const int cols = 4, cw = 480, bar = 30;
    int ch = 0;
    std::vector<cv::Mat> th(n);
    for (int i = 0; i < n; ++i) {
      double sc = double(cw) / M[i].thumb.cols;
      cv::resize(M[i].thumb, th[i], cv::Size(), sc, sc, cv::INTER_AREA);
      ch = std::max(ch, th[i].rows);
    }
    int rowsN = (n + cols - 1) / cols;
    cv::Mat sheet(rowsN * (ch + bar), cols * cw, CV_8UC3, cv::Scalar(25, 25, 25));
    for (int i = 0; i < n; ++i) {
      int x = (i % cols) * cw, y = (i / cols) * (ch + bar);
      th[i].copyTo(sheet(cv::Rect(x, y, cw, th[i].rows)));
      cv::rectangle(sheet, cv::Rect(x, y, cw, ch + bar), cv::Scalar(90, 90, 90), 1);
      putOutlined(sheet, std::to_string(i), cv::Point(x + 8, y + 46), 1.6, cv::Scalar(0, 255, 255), 3);
      cv::putText(sheet, M[i].name + (M[i].mapLocalized ? "  [map ok]" : "  [no map match]"), cv::Point(x + 6, y + ch + 21), cv::FONT_HERSHEY_SIMPLEX, 0.5, cv::Scalar(235, 235, 235), 1, cv::LINE_AA);
    }
    R.contactPath = (fs::path(outDir) / "contact_sheet.jpg").string();
    writeImageChecked(R.contactPath, sheet, {cv::IMWRITE_JPEG_QUALITY, 90});
  }

  // ---------------- JSON
  JsonWriter j;
  j.beginObject();
  j.kv("note", "Diagnostics only. Thresholds and decisions are those of the normal pipeline; null = not computable for that pair.");
  j.key("summary").beginObject();
  j.kv("images", n).kv("possible_pairs", int(rows.size())).kv("pairs_examined_by_pipeline", int(s.pairs.size()))
      .kv("pairs_not_examined", int(rows.size() - s.pairs.size()));
  j.key("by_status").beginObject();
  for (auto& kv : cntStatus) j.kv(kv.first, kv.second);
  j.endObject();
  j.key("by_reason_code").beginObject();
  for (auto& kv : byCode) j.kv(kv.first, kv.second);
  j.endObject();
  j.key("why_not_all_pairs_were_examined").beginArray();
  for (auto& k : s.skipped)
    j.beginObject().kv("a", M[k.a].name).kv("b", M[k.b].name)
        .kv("reason", "map prefilter: both images localised on the map and their footprint centres are farther apart than 1.25*(r_a+r_b)")
        .kv("centre_distance_map_px", k.centreDistance).kv("limit_map_px", k.limit).endObject();
  j.endArray();
  j.endObject();

  j.key("images").beginArray();
  for (int i = 0; i < n; ++i)
    j.beginObject().kv("index", i).kv("name", M[i].name).kv("width", M[i].width).kv("height", M[i].height).kv("keypoints", int(M[i].kps.size()))
        .kv("map_localized", M[i].mapLocalized).kv("map_note", M[i].mapNote).endObject();
  j.endArray();

  j.key("pairs").beginArray();
  for (auto& w : rows) {
    const PairResult& r = w.r;
    bool run = w.examined || true;  // metrics exist for every pair (not-examined pairs come from a diagnostic-only run)
    (void)run;
    j.beginObject();
    j.kv("index_a", w.a).kv("index_b", w.b).kv("name_a", M[w.a].name).kv("name_b", M[w.b].name);
    j.kv("keypoints_a", int(M[w.a].kps.size())).kv("keypoints_b", int(M[w.b].kps.size()));
    j.kv("initial_matches_a_to_b", r.rawFw).kv("initial_matches_b_to_a", r.rawBw).kv("mutual_matches", r.matches);
    j.opt("inliers", r.hasModel, r.inliers).opt("inlier_ratio", r.hasModel, r.inlierRatio);
    j.opt("reprojection_rms_px_original", r.hasModel, r.rms).opt("reprojection_rms_px_work", r.hasModel, r.rms * r.workScale);
    j.opt("inlier_spread", r.hasModel, r.dSpread).opt("overlap_percent", r.hasModel, 100 * r.dOverlap);
    j.opt("rotation_deg", r.hasModel, r.rotDeg).opt("scale", r.hasModel, r.scale);
    j.opt("second_model_inliers", r.secondInliers >= 0, r.secondInliers);
    j.kv("status", w.status).kv("pairwise_result_before_global_adjustment", w.before).kv("reason_code", w.code).kv("reason_detail", w.detail);
    if (w.status == "not_examined") j.kv("diagnostic_only_matching_outcome", w.diagOutcome);
    if (w.examined && w.r.accepted) j.opt("global_alignment_rms_px", true, w.r.alignRms);
    j.endObject();
  }
  j.endArray();

  j.key("top_rejected_pairs_explained").beginArray();
  for (size_t k = 0; k < prom.size(); ++k) {
    const Row* w = prom[k];
    j.beginObject().kv("rank", int(k + 1)).kv("a", M[w->a].name).kv("b", M[w->b].name).kv("reason_code", w->code)
        .kv("image", fs::path(R.correspondencePaths[k]).filename().string()).kv("explanation", explain(*w, M[w->a].name, M[w->b].name)).endObject();
  }
  j.endArray();
  j.endObject();
  R.jsonPath = (fs::path(outDir) / "pair_diagnostics.json").string();
  writeTextChecked(R.jsonPath, j.str());  // written last: a JSON file never references images that failed to be written
  return R;
}

}  // namespace pcb
