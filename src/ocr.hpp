// Optional OCR (MM-016). Runs after the mosaic pipeline and never changes it. Everything here is independent of the
// inference runtime; only ocr_onnx.cpp (built with -DPCB_WITH_OCR=ON) depends on ONNX Runtime.
#pragma once
#include <functional>
#include <memory>
#include "common.hpp"

namespace pcb {

struct OcrText {
  std::string text;
  double confidence = 0;              // mean probability of the decoded characters, 0..1
  double angle = 0;                   // reading direction, degrees clockwise on screen, [0, 360)
  std::vector<cv::Point2d> polygon;   // source macro px: top-left, top-right, bottom-right, bottom-left of the text
};

struct OcrModels {
  std::function<cv::Mat(const cv::Mat& nchw)> detect;     // 1x3xHxW -> HxW CV_32F text probability
  std::function<cv::Mat(const cv::Mat& nchw)> recognize;  // 1x3x48xW -> TxC CV_32F class probabilities
  std::vector<std::string> charset;                       // class index -> UTF-8; index 0 is the CTC blank
};

struct OcrOptions {
  int maxSide = 2000;             // detection input: long side limit (px)
  double pixelThreshold = 0.3;    // PP-OCR defaults
  double boxThreshold = 0.5;
  double unclipRatio = 1.6;
  double minConfidence = 0.5;
};

double normalizeDegrees(double a);                              // -> [0, 360)
double readingAngle(const std::vector<cv::Point2d>& quad);      // direction of top-left -> top-right
std::vector<cv::Point2d> transformPolygon(const Aff& T, const std::vector<cv::Point2d>& poly);
std::vector<cv::RotatedRect> textBoxes(const cv::Mat& prob, const OcrOptions& o);  // in probability-map px
std::pair<std::string, double> ctcDecode(const cv::Mat& probs, const std::vector<std::string>& charset);
std::vector<OcrText> recognizeImage(const cv::Mat& bgr, const OcrModels& m, const OcrOptions& o = OcrOptions());

// Writes <outputDir>/ocr.json. T[i] maps macro i px to output (mosaic) px and is used only if placed[i].
struct OcrImage { std::string name; bool placed = false; Aff T = identity(); std::vector<OcrText> texts; };
std::string writeOcrJson(const std::string& outputDir, const std::vector<OcrImage>& images, int outWidth, int outHeight);

bool ocrAvailable();                                            // false in a build without ONNX Runtime
OcrModels loadOcrModels(const std::string& dir);                 // needs dir/det.onnx and dir/rec.onnx

}  // namespace pcb
