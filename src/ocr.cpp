#include "ocr.hpp"
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <opencv2/imgproc.hpp>
#include "json.hpp"

namespace pcb {
namespace fs = std::filesystem;
namespace {

// NCHW float blob with the PP-OCR normalisation (x/255 - 0.5) / 0.5, BGR order, zero padded to `width`.
cv::Mat toBlob(const cv::Mat& bgr, int width) {
  int size[4] = {1, 3, bgr.rows, width};
  cv::Mat blob(4, size, CV_32F, cv::Scalar(0));
  for (int y = 0; y < bgr.rows; ++y)
    for (int x = 0; x < bgr.cols; ++x) {
      const cv::Vec3b& p = bgr.at<cv::Vec3b>(y, x);
      for (int c = 0; c < 3; ++c) blob.ptr<float>(0, c, y)[x] = p[c] / 127.5f - 1.f;
    }
  return blob;
}

// Corners of `box` read in direction `deg`, ordered top-left, top-right, bottom-right, bottom-left of the text.
std::vector<cv::Point2d> orientedQuad(const cv::RotatedRect& box, double deg, double w, double h) {
  const double r = deg * CV_PI / 180;
  const cv::Point2d c(box.center.x, box.center.y), d(std::cos(r) * w / 2, std::sin(r) * w / 2),
      n(-std::sin(r) * h / 2, std::cos(r) * h / 2);
  return {c - d - n, c + d - n, c + d + n, c - d + n};
}

double distanceFromUpright(double a) { return std::min(a, 360 - a); }

}  // namespace

double normalizeDegrees(double a) {
  a = std::fmod(a, 360.0);
  if (a < 0) a += 360.0;
  return a >= 360.0 - 1e-9 ? 0.0 : a;
}

double readingAngle(const std::vector<cv::Point2d>& q) {
  return normalizeDegrees(std::atan2(q.at(1).y - q.at(0).y, q.at(1).x - q.at(0).x) * 180.0 / CV_PI);
}

std::vector<cv::Point2d> transformPolygon(const Aff& T, const std::vector<cv::Point2d>& poly) {
  std::vector<cv::Point2d> out;
  for (auto& p : poly) out.push_back(apply(T, p));
  return out;
}

std::vector<cv::RotatedRect> textBoxes(const cv::Mat& prob, const OcrOptions& o) {
  CV_Assert(prob.type() == CV_32F);
  cv::Mat bin = prob > o.pixelThreshold;
  cv::dilate(bin, bin, cv::Mat::ones(2, 2, CV_8U));
  std::vector<std::vector<cv::Point>> contours;
  cv::findContours(bin, contours, cv::RETR_LIST, cv::CHAIN_APPROX_SIMPLE);
  std::vector<cv::RotatedRect> out;
  for (auto& c : contours) {
    cv::RotatedRect r = cv::minAreaRect(c);
    if (std::min(r.size.width, r.size.height) < 3) continue;
    const cv::Rect b = cv::boundingRect(c) & cv::Rect(0, 0, prob.cols, prob.rows);
    cv::Mat mask = cv::Mat::zeros(b.size(), CV_8U);
    cv::fillPoly(mask, std::vector<std::vector<cv::Point>>{c}, cv::Scalar(255), cv::LINE_8, 0, -b.tl());
    if (cv::mean(prob(b), mask)[0] < o.boxThreshold) continue;
    // DB predicts a shrunk region: grow it by area * ratio / perimeter.
    const float grow = float(r.size.area() * o.unclipRatio / (2 * (r.size.width + r.size.height)));
    r.size.width += 2 * grow;
    r.size.height += 2 * grow;
    out.push_back(r);
  }
  std::sort(out.begin(), out.end(), [](const cv::RotatedRect& a, const cv::RotatedRect& b) {
    return a.center.y != b.center.y ? a.center.y < b.center.y : a.center.x < b.center.x;
  });
  return out;
}

std::pair<std::string, double> ctcDecode(const cv::Mat& probs, const std::vector<std::string>& charset) {
  if (probs.type() != CV_32F || probs.cols != int(charset.size()))
    throw UserError("OCR recognition model does not match its character set");
  std::string text;
  double sum = 0;
  int count = 0, previous = 0;
  for (int t = 0; t < probs.rows; ++t) {
    const float* p = probs.ptr<float>(t);
    const int best = int(std::max_element(p, p + probs.cols) - p);
    if (best != 0 && best != previous) { text += charset[best]; sum += p[best]; ++count; }
    previous = best;
  }
  return {text, count ? sum / count : 0.0};
}

std::vector<OcrText> recognizeImage(const cv::Mat& bgr, const OcrModels& m, const OcrOptions& o) {
  CV_Assert(bgr.type() == CV_8UC3);
  // detection input: short side at least 736, long side at most maxSide, both multiples of 32
  double f = std::max(1.0, 736.0 / std::min(bgr.cols, bgr.rows));
  f = std::min(f, double(o.maxSide) / std::max(bgr.cols, bgr.rows));
  const cv::Size in(std::max(32, cvRound(bgr.cols * f / 32) * 32), std::max(32, cvRound(bgr.rows * f / 32) * 32));
  cv::Mat small;
  cv::resize(bgr, small, in, 0, 0, f < 1 ? cv::INTER_AREA : cv::INTER_LINEAR);
  const cv::Mat prob = m.detect(toBlob(small, in.width));
  if (prob.size() != in) throw UserError("unexpected OCR detection output size");
  const double sx = double(bgr.cols) / in.width, sy = double(bgr.rows) / in.height;

  std::vector<OcrText> out;
  for (const cv::RotatedRect& box : textBoxes(prob, o)) {
    // back to source px: transform the corners and fit the rectangle again (sx and sy differ slightly)
    cv::Point2f pts[4];
    box.points(pts);
    for (auto& p : pts) p = cv::Point2f(float(p.x * sx), float(p.y * sy));
    const cv::RotatedRect src = cv::minAreaRect(std::vector<cv::Point2f>(pts, pts + 4));
    double axis = src.angle, w = src.size.width, h = src.size.height;
    if (w < h) { std::swap(w, h); axis += 90; }
    if (h < 2) continue;
    // Elongated boxes can be read two ways along the long side; near-square ones (e.g. "J1") four ways.
    const int step = w / h >= 1.5 ? 180 : 90;
    OcrText best;
    for (int turn = 0; turn < 360; turn += step) {
      const double deg = normalizeDegrees(axis + turn);
      const bool swapped = turn == 90 || turn == 270;
      const double cw = swapped ? h : w, ch = swapped ? w : h;
      const std::vector<cv::Point2d> quad = orientedQuad(src, deg, cw, ch);
      const int H = 48, W = std::max(8, std::min(3200, int(std::ceil(H * cw / ch))));
      const cv::Point2f from[3] = {cv::Point2f(quad[0]), cv::Point2f(quad[1]), cv::Point2f(quad[3])};
      const cv::Point2f to[3] = {{0, 0}, {float(W), 0}, {0, float(H)}};
      cv::Mat crop;
      cv::warpAffine(bgr, crop, cv::getAffineTransform(from, to), cv::Size(W, H), cv::INTER_CUBIC, cv::BORDER_REPLICATE);
      const auto r = ctcDecode(m.recognize(toBlob(crop, std::max(W, 320))), m.charset);
      if (r.first.empty()) continue;
      const bool better = r.second > best.confidence + 0.02 ||
                          (r.second > best.confidence - 0.02 && distanceFromUpright(deg) < distanceFromUpright(best.angle));
      if (best.text.empty() || better) best = {r.first, r.second, deg, quad};
    }
    if (!best.text.empty() && best.confidence >= o.minConfidence) out.push_back(best);
  }
  return out;
}

std::string writeOcrJson(const std::string& outputDir, const std::vector<OcrImage>& images, int outWidth, int outHeight) {
  JsonWriter j;
  auto polygon = [&](const std::string& key, const std::vector<cv::Point2d>& p) {
    j.key(key).beginArray();
    for (auto& q : p) j.numbers({q.x, q.y});
    j.endArray();
  };
  j.beginObject().kv("schema_version", 1);
  j.key("conventions").beginObject()
      .kv("polygon", "source macro pixels, origin top-left, x right, y down; text order: top-left, top-right, bottom-right, bottom-left")
      .kv("angle", "degrees of the reading direction, clockwise on screen, 0 = left to right, range [0, 360)")
      .kv("mosaic_polygon", "output pixels of the full mosaic (the ROI output when --roi is used; global across tiles); null if the macro was not placed")
      .endObject();
  j.kv("mosaic_width", outWidth).kv("mosaic_height", outHeight);
  j.key("images").beginArray();
  for (size_t i = 0; i < images.size(); ++i)
    j.beginObject().kv("macro_id", int(i)).kv("name", images[i].name).kv("placed", images[i].placed)
        .kv("text_count", int(images[i].texts.size())).endObject();
  j.endArray();
  j.key("texts").beginArray();
  for (size_t i = 0; i < images.size(); ++i)
    for (const OcrText& t : images[i].texts) {
      j.beginObject().kv("text", t.text).kv("confidence", t.confidence).kv("angle", t.angle);
      polygon("polygon", t.polygon);
      j.kv("macro_id", int(i));
      if (images[i].placed) {
        const auto p = transformPolygon(images[i].T, t.polygon);
        polygon("mosaic_polygon", p);
        j.kv("mosaic_angle", readingAngle(p));
        const cv::Rect_<double> all(0, 0, outWidth, outHeight);
        bool inside = true;
        for (auto& q : p) inside = inside && all.contains(q);
        j.kv("inside_output", inside);
      } else {
        j.opt("mosaic_polygon", false, 0);
        j.opt("mosaic_angle", false, 0);
        j.kv("inside_output", false);
      }
      j.endObject();
    }
  j.endArray().endObject();
  const std::string path = (fs::path(outputDir) / "ocr.json").string();
  std::ofstream f(path, std::ios::binary);
  f << j.str();
  f.close();
  if (!f) throw UserError("cannot write " + path);
  return path;
}

}  // namespace pcb
