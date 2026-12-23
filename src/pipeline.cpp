// Orchestration: analysis -> placement -> rendering -> files (+ report, manifest, diagnostic image).
#include "pipeline.hpp"
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>
#include "json.hpp"

namespace fs = std::filesystem;
namespace pcb {

static void logv(const Options& o, const std::string& s) { if (o.verbose) std::cerr << s << std::endl; }

Session analyze(const Options& o) {
  Session s;
  s.opts = o;
  auto files = listImages(o.macroDir);
  if (files.empty()) throw UserError("no images found in " + o.macroDir);
  s.map = loadMap(o);
  s.macros.resize(files.size());
  for (size_t i = 0; i < files.size(); ++i) {
    s.macros[i].path = files[i];
    s.macros[i].name = fs::path(files[i]).filename().string();
    analyzeMacro(s.macros[i], s.map, o);
    logv(o, "analysed " + s.macros[i].name + ": " + std::to_string(s.macros[i].kps.size()) + " features, map " +
                (s.macros[i].mapLocalized ? "ok (" + std::to_string(s.macros[i].mapInliers) + " inliers)" : "FAILED: " + s.macros[i].mapNote));
  }
  const int n = int(s.macros.size());

  // candidate pairs: the map only restricts the search when both images are localised
  struct Foot { cv::Point2d c; double r = 0; };
  std::vector<Foot> foot(n);
  for (int i = 0; i < n; ++i) {
    if (!s.macros[i].mapLocalized) continue;
    auto fp = footprint(s.macros[i].toMap, s.macros[i].width, s.macros[i].height);
    cv::Point2d c(0, 0);
    for (auto& p : fp) { c.x += p.x / 4; c.y += p.y / 4; }
    double r = 0;
    for (auto& p : fp) r = std::max(r, std::hypot(p.x - c.x, p.y - c.y));
    foot[i] = {c, r};
  }
  std::vector<std::pair<int, int>> cand;
  for (int i = 0; i < n; ++i)
    for (int j = i + 1; j < n; ++j) {
      if (s.macros[i].mapLocalized && s.macros[j].mapLocalized &&
          std::hypot(foot[i].c.x - foot[j].c.x, foot[i].c.y - foot[j].c.y) > 1.25 * (foot[i].r + foot[j].r)) {
        s.pairsSkippedByMap++;
        s.skipped.push_back({i, j, std::hypot(foot[i].c.x - foot[j].c.x, foot[i].c.y - foot[j].c.y), 1.25 * (foot[i].r + foot[j].r)});
        continue;
      }
      cand.emplace_back(i, j);
    }
  logv(o, "matching " + std::to_string(cand.size()) + " candidate pairs (" + std::to_string(s.pairsSkippedByMap) + " skipped by map)");
  s.pairs.resize(cand.size());
  cv::parallel_for_(cv::Range(0, int(cand.size())), [&](const cv::Range& r) {
    for (int k = r.start; k < r.end; ++k) s.pairs[k] = matchPair(s.macros[cand[k].first], s.macros[cand[k].second], cand[k].first, cand[k].second, o);
  });

  s.align = globalAlign(s.macros, s.pairs, o);
  s.compMap = registerToMap(s.macros, s.align);

  s.baseBytes = double(s.map.color.total() * 3 + s.map.desc.total() * 4 + s.map.kps.size() * sizeof(cv::KeyPoint));
  for (auto& m : s.macros) {
    s.baseBytes += double(m.thumb.total() * 3 + m.desc.total() * 4 + m.kps.size() * sizeof(cv::KeyPoint));
    s.largestSrcBytes = std::max(s.largestSrcBytes, double(m.width) * m.height * 3);
  }
  for (int i = 0; i < n; ++i)
    if (!s.macros[i].mapLocalized) s.warnings.push_back(s.macros[i].name + ": no direct match on the map (" + s.macros[i].mapNote + ")");
  return s;
}

static cv::Scalar colorFor(int i) {
  cv::Mat hsv(1, 1, CV_8UC3, cv::Scalar((i * 37) % 180, 255, 255)), bgr;
  cv::cvtColor(hsv, bgr, cv::COLOR_HSV2BGR);
  cv::Vec3b v = bgr.at<cv::Vec3b>(0, 0);
  return cv::Scalar(v[0], v[1], v[2]);
}

static void drawPoly(cv::Mat& img, const std::vector<cv::Point2d>& p, cv::Scalar c, int th) {
  std::vector<cv::Point> q;
  for (auto& x : p) q.emplace_back(int(std::lround(x.x)), int(std::lround(x.y)));
  cv::polylines(img, q, true, c, th, cv::LINE_AA);
}

RunResult produce(Session& s, const Options& o) {
  auto& M = s.macros;
  const int n = int(M.size());
  RunResult R;
  Placement pl = buildPlacement(M, s.align, s.compMap, o);
  if (o.experimentalGroupBridging) R.bridging = applyGroupBridging(s, pl, o);
  bool anyPlaced = std::any_of(pl.placed.begin(), pl.placed.end(), [](char c) { return c != 0; });
  if (!anyPlaced) throw UserError("no macro could be placed");
  R.mapValid = pl.mapValid; R.k = pl.k; R.scale = o.scale;

  cv::Rect region = pl.canvas;
  if (o.hasRoi) {
    if (!pl.mapValid) throw UserError("--roi requires a reliable map registration, but no group of macros could be located on the map; refusing to guess the crop (see report for details)");
    cv::Rect2d mapRect(0, 0, s.map.color.cols, s.map.color.rows);
    if ((mapRect & o.roi).area() <= 0) throw UserError("--roi lies completely outside the map image");
    region = cv::Rect(int(std::lround(o.roi.x * pl.k)), int(std::lround(o.roi.y * pl.k)),
                      std::max(1, int(std::lround(o.roi.width * pl.k))), std::max(1, int(std::lround(o.roi.height * pl.k))));
  }
  R.region = region; R.width = region.width; R.height = region.height;

  auto gains = computeGains(M, pl);
  std::vector<uint8_t> hard;
  auto seams = computeHardSeams(M, pl, s.pairs, s.align, o, hard);
  RenderCtx ctx = makeRenderCtx(M, pl, gains, hard, o);

  OutputPlan plan = planOutput(o, region.width, region.height, s.largestSrcBytes, s.baseBytes);  // may throw before any allocation
  R.mode = plan.mode; R.modeReason = plan.reason;
  R.estimatedMB = plan.mode == "single" ? plan.estSingleMB : plan.estTileMB;
  fs::create_directories(o.outputDir);

  struct TileRec { std::string file; int x, y, w, h; bool empty; };
  std::vector<TileRec> tiles;
  long long covered = 0;
  const std::vector<int> pngParams = {cv::IMWRITE_PNG_COMPRESSION, 3};
  auto coverCount = [](const cv::Mat& img) { cv::Mat a; cv::extractChannel(img, a, 3); return (long long)cv::countNonZero(a); };

  if (plan.mode == "single") {
    cv::Mat img = renderRegion(ctx, region, 0);
    covered = coverCount(img);
    std::string f = (fs::path(o.outputDir) / "mosaic.png").string();
    if (!cv::imwrite(f, img, pngParams)) throw std::runtime_error("cannot write " + f);
    R.files.push_back(f);
  } else {
    for (int ty = 0; ty < region.height; ty += o.tileSize)
      for (int tx = 0; tx < region.width; tx += o.tileSize) {
        int tw = std::min(o.tileSize, region.width - tx), th = std::min(o.tileSize, region.height - ty);
        cv::Mat img = renderRegion(ctx, cv::Rect(region.x + tx, region.y + ty, tw, th), o.tileMargin);
        long long c = coverCount(img);
        covered += c;
        std::string name = "tile_x" + std::to_string(tx) + "_y" + std::to_string(ty) + ".png";
        std::string f = (fs::path(o.outputDir) / name).string();
        if (!cv::imwrite(f, img, pngParams)) throw std::runtime_error("cannot write " + f);
        tiles.push_back({name, tx, ty, tw, th, c == 0});
        R.files.push_back(f);
      }
  }
  R.coveragePercent = 100.0 * double(covered) / (double(region.width) * region.height);

  // ---- per-image results
  R.names.resize(n); R.T.resize(n); R.placed = pl.placed;
  for (int i = 0; i < n; ++i) { R.names[i] = M[i].name; R.T[i] = mul(translation(-region.x, -region.y), pl.T[i]); }

  // ---- manifest
  if (plan.mode == "tiles") {
    JsonWriter j;
    j.beginObject();
    j.kv("width", region.width).kv("height", region.height).kv("tile_size", o.tileSize).kv("tile_margin_rendered", o.tileMargin);
    j.key("output_to_map").beginObject();
    j.kv("valid", pl.mapValid);
    if (pl.mapValid) {
      j.kv("output_px_per_map_px", pl.k);
      j.kv("map_x_of_output_origin", region.x / pl.k).kv("map_y_of_output_origin", region.y / pl.k);
      j.kv("formula", "map_x = map_x_of_output_origin + x / output_px_per_map_px; same for y");
    }
    j.endObject();
    j.key("tiles").beginArray();
    for (auto& t : tiles) {
      j.beginObject().kv("file", t.file).kv("x", t.x).kv("y", t.y).kv("width", t.w).kv("height", t.h).kv("empty", t.empty).endObject();
    }
    j.endArray().endObject();
    R.manifestPath = (fs::path(o.outputDir) / "manifest.json").string();
    std::ofstream(R.manifestPath) << j.str();
  }

  // ---- diagnostic image (separate from the output)
  {
    cv::Mat d = s.map.color.clone();
    for (int i = 0; i < n; ++i) {
      if (M[i].mapLocalized) drawPoly(d, footprint(M[i].toMap, M[i].width, M[i].height), colorFor(i), 1);
      if (pl.placed[i] && pl.mapValid) {
        auto fp = footprint(pl.T[i], M[i].width, M[i].height);
        for (auto& p : fp) { p.x /= pl.k; p.y /= pl.k; }
        drawPoly(d, fp, colorFor(i), 3);
        cv::Point2d c(0, 0);
        for (auto& p : fp) { c.x += p.x / 4; c.y += p.y / 4; }
        cv::putText(d, std::to_string(i), cv::Point(int(c.x) - 8, int(c.y) + 6), cv::FONT_HERSHEY_SIMPLEX, 0.7, colorFor(i), 2, cv::LINE_AA);
      }
    }
    if (o.hasRoi) cv::rectangle(d, o.roi, cv::Scalar(0, 255, 255), 2);
    cv::putText(d, "thick = final placement, thin = direct map match, yellow = ROI", cv::Point(10, 24), cv::FONT_HERSHEY_SIMPLEX, 0.6, cv::Scalar(255, 255, 255), 2, cv::LINE_AA);
    R.diagnosticPath = (fs::path(o.outputDir) / "diagnostic_map.png").string();
    cv::imwrite(R.diagnosticPath, d);
  }

  // ---- JSON report
  {
    JsonWriter j;
    j.beginObject();
    j.kv("tool", "pcb-mosaic");
    j.key("inputs").beginObject().kv("map", s.map.path).kv("macro_dir", o.macroDir).kv("macro_count", n)
        .kv("map_width", s.map.color.cols).kv("map_height", s.map.color.rows).endObject();
    j.key("output").beginObject();
    j.kv("mode", plan.mode).kv("mode_reason", plan.reason).kv("width", region.width).kv("height", region.height);
    j.kv("scale_output_px_per_median_macro_px", o.scale);
    j.kv("coverage_percent", R.coveragePercent).kv("estimated_peak_memory_mb", R.estimatedMB)
        .kv("estimated_single_memory_mb", plan.estSingleMB).kv("max_memory_mb", o.maxMemoryMB);
    j.kv("full_canvas_width", pl.canvas.width).kv("full_canvas_height", pl.canvas.height);
    j.kv("tile_count", int(tiles.size()));
    if (o.hasRoi) j.key("roi_map_px").numbers({o.roi.x, o.roi.y, o.roi.width, o.roi.height});
    j.key("output_to_map").beginObject().kv("valid", pl.mapValid);
    if (pl.mapValid) j.kv("output_px_per_map_px", pl.k).kv("map_x_of_output_origin", region.x / pl.k).kv("map_y_of_output_origin", region.y / pl.k);
    j.endObject();
    j.endObject();
    j.key("alignment").beginObject().kv("model", s.align.model).kv("rms_similarity_px", s.align.rmsSim).kv("rms_affine_px", s.align.rmsAff)
        .kv("model_note", s.align.modelNote).kv("exposure_compensation", "per-image, per-channel gains from overlap statistics").endObject();

    if (o.experimentalGroupBridging) {
      const BridgingResult& br = R.bridging;
      j.key("experimental_group_bridging").beginObject();
      j.kv("images_placed_before", br.placedBefore).kv("images_placed_after", br.placedAfter);
      j.key("bridges").beginArray();
      for (auto& d : br.decisions) {
        j.beginObject().kv("group_a", d.ga).kv("group_b", d.gb).kv("accepted", d.accepted).kv("reason", d.reason)
            .kv("moved_group", d.movedGroup).kv("map_check", d.mapCheck);
        j.opt("map_disagreement_px", d.mapDisagreementPx >= 0, d.mapDisagreementPx);
        j.opt("fit_rms_mosaic_px", d.fitRmsPx >= 0, d.fitRmsPx);
        j.kv("held_out_blocks_agree", d.agreeBlocks).kv("held_out_blocks_disagree", d.disagreeBlocks).kv("held_out_blocks_ambiguous", d.ambiguousBlocks);
        j.key("supporting_pairs").beginArray();
        for (auto& p : d.supporters) j.beginObject().kv("a", M[p.first].name).kv("b", M[p.second].name).endObject();
        j.endArray();
        j.key("excluded_candidates").beginArray();
        for (auto& e : d.excluded) j.beginObject().kv("a", M[e.first.first].name).kv("b", M[e.first.second].name).kv("reason", e.second).endObject();
        j.endArray();
        j.key("moved_images").beginArray();
        for (int i : d.images) j.value(M[i].name);
        j.endArray();
        j.endObject();
      }
      j.endArray();
      j.endObject();
    }

    j.key("images").beginArray();
    for (int i = 0; i < n; ++i) {
      j.beginObject().kv("index", i).kv("name", M[i].name).kv("width", M[i].width).kv("height", M[i].height)
          .kv("features", int(M[i].kps.size()))
          .kv("map_localized_directly", M[i].mapLocalized).kv("map_inliers", M[i].mapInliers).kv("map_rms_map_px", M[i].mapRms)
          .kv("map_note", M[i].mapNote).kv("group", s.align.compOf[i]).kv("placed", bool(pl.placed[i]));
      if (!pl.note[i].empty()) j.kv("placement_note", pl.note[i]);
      if (pl.placed[i]) {
        const Aff& T = R.T[i];
        j.key("transform_macro_to_output").numbers({T(0, 0), T(0, 1), T(0, 2), T(1, 0), T(1, 1), T(1, 2)});
        j.key("gain_bgr").numbers({gains[i][0], gains[i][1], gains[i][2]});
      }
      j.endObject();
    }
    j.endArray();

    j.key("groups").beginArray();
    for (size_t c = 0; c < s.align.comps.size(); ++c) {
      bool placed = pl.placed[s.align.comps[c][0]];
      j.beginObject().kv("id", int(c)).kv("size", int(s.align.comps[c].size())).kv("placed", placed)
          .kv("located_on_map", s.compMap[c].localized).kv("map_support_images", s.compMap[c].support).kv("map_note", s.compMap[c].note);
      j.key("images").beginArray();
      for (int i : s.align.comps[c]) j.value(M[i].name);
      j.endArray();
      if (s.align.comps.size() > 1 && s.align.comps[c].size() == 1) j.kv("kind", "isolated");
      j.endObject();
    }
    j.endArray();

    j.kv("pairs_skipped_because_far_apart_on_map", int(s.pairsSkippedByMap));
    j.key("pairs").beginArray();
    for (auto& p : s.pairs) {
      j.beginObject().kv("a", M[p.a].name).kv("b", M[p.b].name).kv("status", p.accepted ? "accepted" : "rejected");
      if (!p.accepted) j.kv("reason", p.reason);
      j.kv("matches", p.matches).kv("inliers", p.inliers).kv("inlier_ratio", p.inlierRatio).kv("reprojection_rms_px", p.rms)
          .kv("inlier_spread", p.spread).kv("overlap_fraction", p.overlapFrac).kv("rotation_deg", p.rotDeg).kv("relative_scale", p.scale);
      if (p.accepted) j.kv("global_alignment_rms_px", p.alignRms).kv("loop_check", p.loopStatus);
      j.endObject();
    }
    j.endArray();

    j.key("hard_seams").beginArray();
    for (auto& h : seams) {
      cv::Rect r = h.rect;
      j.beginObject().kv("a", M[h.a].name).kv("b", M[h.b].name).kv("reason", h.reason + " (single source used in this overlap)")
          .key("region_output_px_xywh").numbers({double(r.x - region.x), double(r.y - region.y), double(r.width), double(r.height)});
      j.endObject();
    }
    j.endArray();
    j.key("warnings").beginArray();
    for (auto& w : s.warnings) j.value(w);
    j.endArray();
    j.endObject();
    R.reportPath = (fs::path(o.outputDir) / "report.json").string();
    std::ofstream(R.reportPath) << j.str();
  }
  return R;
}

RunResult run(const Options& o) {
  Session s = analyze(o);
  return produce(s, o);
}

cv::Mat assembleFromManifest(const std::string& manifestPath) {
  cv::FileStorage fsr(manifestPath, cv::FileStorage::READ);
  if (!fsr.isOpened()) throw UserError("cannot open manifest " + manifestPath);
  int W = (int)fsr["width"], H = (int)fsr["height"];
  cv::Mat out = cv::Mat::zeros(H, W, CV_8UC4);
  cv::FileNode tiles = fsr["tiles"];
  fs::path dir = fs::path(manifestPath).parent_path();
  for (auto it = tiles.begin(); it != tiles.end(); ++it) {
    cv::FileNode t = *it;
    std::string file = (std::string)t["file"];
    int x = (int)t["x"], y = (int)t["y"], w = (int)t["width"], h = (int)t["height"];
    cv::Mat img = cv::imread((dir / file).string(), cv::IMREAD_UNCHANGED);
    if (img.empty() || img.cols != w || img.rows != h || img.type() != CV_8UC4) throw UserError("bad tile " + file);
    img.copyTo(out(cv::Rect(x, y, w, h)));
  }
  return out;
}

}  // namespace pcb
