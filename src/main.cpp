#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <sstream>
#include "ocr.hpp"
#include "pipeline.hpp"

static void usage() {
  std::cout <<
R"(pcb-mosaic - stitch overlapping macro photos of a PCB into one high-detail image

Required:
  --map FILE            small overview photo of the whole board (reference only, never rendered)
  --macros DIR          folder with the macro photos
Optional:
  --output DIR          output folder (default: out)
  --roi x,y,w,h         region of interest in MAP pixel coordinates
  --scale S             output px per (median) macro px (default 1.0 = native macro resolution)
  --output-mode M       auto (default) | single | tiles
  --max-memory-mb N     peak-memory budget used for the single/tiles decision (default 4096)
  --tile-size N         nominal tile size in px (default 1024)
  --tile-margin N       extra pixels rendered around each tile and cropped before saving (default 16)
  --model M             auto (default) | similarity | affine  (global alignment model)
  --work-size N         long side used for feature detection (default 1600)
  --max-features N      SIFT features per macro (default 4000)
  --blend-width PX      width of the soft transition at seams, output px (default 16)
  --hard-seam-px PX     alignment RMS above which one source is chosen in an overlap (default 1.5)
  --pair-diagnostics    analysis only: write pair_diagnostics.json, pair_matrix.png, contact_sheet.jpg and
                        correspondence images for the most promising rejected pairs (no rendering)
  --group-consensus-diagnostics
                        analysis only: write group_consensus.json describing whether rejected pairs between
                        different alignment groups independently support the same relative placement
                        (diagnostics only: nothing is accepted, connected or merged; no rendering)
  --experimental-group-bridging
                        EXPERIMENTAL: place a disconnected group when two rejected pairs with four different photos
                        agree and held-out image content confirms them; otherwise placement is unchanged
  --ocr                 also read text from the original macros and write ocr.json (needs an OCR build and models)
  --ocr-models DIR      folder with det.onnx and rec.onnx (default: $PCB_OCR_MODELS, else
                        /usr/local/share/pcb-mosaic/ocr)
  --ocr-max-side N      long side of the text detection input (default 2000; larger finds smaller text, slower)
  --verbose
Exit codes: 0 ok, 2 usage/input error, 3 memory limit, 1 internal error.
)";
}

int main(int argc, char** argv) {
  pcb::Options o;
  bool diag = false, consensus = false, ocr = false;
  const char* env = std::getenv("PCB_OCR_MODELS");
  std::string ocrModelDir = env && *env ? env : "/usr/local/share/pcb-mosaic/ocr";
  pcb::OcrOptions ocrOptions;
  try {
    for (int i = 1; i < argc; ++i) {
      std::string a = argv[i];
      auto next = [&]() -> std::string {
        if (i + 1 >= argc) throw pcb::UserError("missing value for " + a);
        return argv[++i];
      };
      if (a == "--help" || a == "-h") { usage(); return 0; }
      else if (a == "--map") o.mapPath = next();
      else if (a == "--macros") o.macroDir = next();
      else if (a == "--output") o.outputDir = next();
      else if (a == "--roi") {
        std::string v = next();
        for (auto& c : v) if (c == ',') c = ' ';
        std::istringstream is(v);
        double x, y, w, h;
        if (!(is >> x >> y >> w >> h) || w <= 0 || h <= 0) throw pcb::UserError("--roi expects x,y,width,height with positive size");
        o.hasRoi = true; o.roi = cv::Rect2d(x, y, w, h);
      }
      else if (a == "--scale") o.scale = std::stod(next());
      else if (a == "--output-mode") o.outputMode = next();
      else if (a == "--max-memory-mb") o.maxMemoryMB = std::stod(next());
      else if (a == "--tile-size") o.tileSize = std::stoi(next());
      else if (a == "--tile-margin") o.tileMargin = std::stoi(next());
      else if (a == "--model") o.model = next();
      else if (a == "--work-size") o.workSize = std::stoi(next());
      else if (a == "--max-features") o.maxFeatures = std::stoi(next());
      else if (a == "--blend-width") o.blendWidth = std::stod(next());
      else if (a == "--hard-seam-px") o.hardSeamPx = std::stod(next());
      else if (a == "--verbose") o.verbose = true;
      else if (a == "--ocr") ocr = true;
      else if (a == "--ocr-models") ocrModelDir = next();
      else if (a == "--ocr-max-side") ocrOptions.maxSide = std::stoi(next());
      else if (a == "--experimental-group-bridging") o.experimentalGroupBridging = true;
      else if (a == "--pair-diagnostics") diag = true;
      else if (a == "--group-consensus-diagnostics") consensus = true;
      else throw pcb::UserError("unknown argument: " + a);
    }
    if (o.macroDir.empty() || o.mapPath.empty()) { usage(); throw pcb::UserError("--map and --macros are required"); }
    if (o.scale <= 0) throw pcb::UserError("--scale must be > 0");
    if (o.model != "auto" && o.model != "similarity" && o.model != "affine") throw pcb::UserError("--model must be auto, similarity or affine");
    if ((diag || consensus) && o.experimentalGroupBridging)
      throw pcb::UserError("--experimental-group-bridging changes rendering and cannot be combined with analysis-only diagnostics");
    if ((diag || consensus) && ocr) throw pcb::UserError("--ocr cannot be combined with analysis-only diagnostics");
    if (ocrOptions.maxSide < 320 || ocrOptions.maxSide > 8192) throw pcb::UserError("--ocr-max-side must be 320..8192");
    if (diag || consensus) {
      pcb::Session s = pcb::analyze(o);
      if (diag) {
        auto d = pcb::writePairDiagnostics(s, o.outputDir);
        std::cout << "pair diagnostics: " << d.jsonPath << "\n";
        for (auto& rc : d.reasonCounts) std::cout << "  " << rc.first << ": " << rc.second << "\n";
      }
      if (consensus) {
        auto c = pcb::writeGroupConsensus(s, o.outputDir);
        std::cout << "group consensus diagnostics: " << c.jsonPath << "\n";
        for (auto& g : c.report.groupPairs)
          std::cout << "  G" << g.ga << "-G" << g.gb << ": " << g.status << " (" << g.candidates.size() << " candidate(s), review priority "
                    << g.reviewPriority << ", repetition risk " << g.repetitionRisk << ", map check " << g.mapCheck << ")\n";
      }
      return 0;
    }
    pcb::OcrModels models;
    if (ocr) {
      models = pcb::loadOcrModels(ocrModelDir);                  // fail before the expensive work
      std::filesystem::remove(std::filesystem::path(o.outputDir) / "ocr.json");  // never leave a result of an earlier run
    }
    auto r = pcb::run(o);
    std::cout << "mode=" << r.mode << " size=" << r.width << "x" << r.height << " coverage=" << r.coveragePercent
              << "% report=" << r.reportPath << "\n";
    if (o.experimentalGroupBridging) {
      std::cout << "experimental group bridging: images placed " << r.bridging.placedBefore << " -> " << r.bridging.placedAfter << "\n";
      for (auto& d : r.bridging.decisions)
        std::cout << "  G" << d.ga << "-G" << d.gb << ": " << (d.accepted ? "accepted" : "rejected") << " (" << d.reason << ")\n";
    }
    if (ocr) {
      std::vector<pcb::OcrImage> images(r.names.size());
      size_t total = 0;
      for (size_t i = 0; i < images.size(); ++i) {
        images[i].name = r.names[i];
        images[i].placed = r.placed[i] != 0;
        images[i].T = r.T[i];
        const cv::Mat img = pcb::loadColor((std::filesystem::path(o.macroDir) / r.names[i]).string());
        images[i].texts = pcb::recognizeImage(img, models, ocrOptions);
        total += images[i].texts.size();
        if (o.verbose) std::cout << "ocr " << r.names[i] << ": " << images[i].texts.size() << " texts\n";
      }
      std::cout << "ocr: " << total << " texts, " << pcb::writeOcrJson(o.outputDir, images, r.width, r.height) << "\n";
    }
    return 0;
  } catch (const pcb::MemoryLimitError& e) { std::cerr << "memory limit: " << e.what() << "\n"; return 3; }
  catch (const pcb::UserError& e) { std::cerr << "error: " << e.what() << "\n"; return 2; }
  catch (const std::invalid_argument& e) { std::cerr << "error: bad numeric argument\n"; return 2; }
  catch (const std::exception& e) { std::cerr << "internal error: " << e.what() << "\n"; return 1; }
}
