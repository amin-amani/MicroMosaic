// ONNX Runtime backend for the PP-OCRv4 detection and recognition models (CPU).
#include <onnxruntime_cxx_api.h>
#include <filesystem>
#include <sstream>
#include "ocr.hpp"

namespace pcb {
namespace fs = std::filesystem;
namespace {

struct Model {
  Ort::Session session;
  std::string input, output;
  Model(Ort::Env& env, const std::string& path, const Ort::SessionOptions& so) : session(env, path.c_str(), so) {
    Ort::AllocatorWithDefaultOptions a;
    input = session.GetInputNameAllocated(0, a).get();
    output = session.GetOutputNameAllocated(0, a).get();
  }
  // Runs a 4-D float blob and returns the last two output dimensions as a CV_32F matrix.
  cv::Mat run(const cv::Mat& blob) {
    const int64_t shape[4] = {blob.size[0], blob.size[1], blob.size[2], blob.size[3]};
    auto mem = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
    Ort::Value in = Ort::Value::CreateTensor<float>(mem, const_cast<float*>(blob.ptr<float>()), blob.total(), shape, 4);
    const char *in_name = input.c_str(), *out_name = output.c_str();
    auto out = session.Run(Ort::RunOptions{nullptr}, &in_name, &in, 1, &out_name, 1);
    const auto dims = out[0].GetTensorTypeAndShapeInfo().GetShape();
    if (dims.size() < 3) throw UserError("unexpected OCR model output");
    const int rows = int(dims[dims.size() - 2]), cols = int(dims.back());
    return cv::Mat(rows, cols, CV_32F, out[0].GetTensorMutableData<float>()).clone();
  }
};

}  // namespace

bool ocrAvailable() { return true; }

OcrModels loadOcrModels(const std::string& dir) {
  const std::string det = (fs::path(dir) / "det.onnx").string(), rec = (fs::path(dir) / "rec.onnx").string();
  for (auto& p : {det, rec})
    if (!fs::is_regular_file(p)) throw UserError("OCR model not found: " + p + " (see README.md, --ocr-models)");
  try {
    auto env = std::make_shared<Ort::Env>(ORT_LOGGING_LEVEL_ERROR, "pcb-ocr");
    Ort::SessionOptions so;
    so.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_ALL);
    auto d = std::make_shared<Model>(*env, det, so);
    auto r = std::make_shared<Model>(*env, rec, so);
    Ort::AllocatorWithDefaultOptions a;
    auto meta = r->session.GetModelMetadata();
    auto chars = meta.LookupCustomMetadataMapAllocated("character", a);
    if (!chars) throw UserError("OCR recognition model has no character list: " + rec);
    OcrModels m;
    m.charset.push_back("");  // CTC blank
    std::istringstream is(chars.get());
    for (std::string line; std::getline(is, line);) m.charset.push_back(line);
    m.charset.push_back(" ");
    m.detect = [env, d](const cv::Mat& b) { return d->run(b); };
    m.recognize = [env, r](const cv::Mat& b) { return r->run(b); };
    return m;
  } catch (const Ort::Exception& e) {
    throw UserError(std::string("cannot load OCR models: ") + e.what());
  }
}

}  // namespace pcb
