#include "ocr.hpp"

namespace pcb {
bool ocrAvailable() { return false; }
OcrModels loadOcrModels(const std::string&) {
  throw UserError("this build has no OCR support; configure with -DPCB_WITH_OCR=ON (see README.md)");
}
}  // namespace pcb
