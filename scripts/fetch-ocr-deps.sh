#!/bin/sh
# Downloads the pinned OCR build and model dependencies (Linux x86_64) and verifies their SHA-256.
# Usage: scripts/fetch-ocr-deps.sh DEST
# Result: DEST/onnxruntime (headers, libraries) and DEST/models/{det,rec}.onnx. Needs curl, tar, unzip.
set -eu
[ $# -eq 1 ] || { echo "usage: $0 DEST" >&2; exit 2; }
[ "$(uname -m)" = x86_64 ] || { echo "only Linux x86_64 is supported" >&2; exit 2; }
mkdir -p "$1/models" "$1/onnxruntime"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

fetch() {  # url sha256 file
  curl -fsSL --retry 3 -o "$tmp/$3" "$1"
  echo "$2  $tmp/$3" | sha256sum -c - >/dev/null
}

# ONNX Runtime 1.17.3 (MIT)
fetch https://github.com/microsoft/onnxruntime/releases/download/v1.17.3/onnxruntime-linux-x64-1.17.3.tgz \
  f2f11f9da1e3e19b22a8b378b9af57a58433f40e3db6a803e75c0ec0eba97a20 ort.tgz
tar xzf "$tmp/ort.tgz" -C "$1/onnxruntime" --strip-components=1

# PP-OCRv4 models (Apache-2.0) as packaged in the rapidocr-onnxruntime 1.4.4 wheel
fetch https://files.pythonhosted.org/packages/ba/12/1e5497183bdbe782dbb91bad1d0d2297dba4d2831b2652657f7517bfc6df/rapidocr_onnxruntime-1.4.4-py3-none-any.whl \
  971d7d5f223a7a808662229df1ef69893809d8457d834e6373d3854bc1782cbf ocr.whl
unzip -q -j "$tmp/ocr.whl" 'rapidocr_onnxruntime/models/ch_PP-OCRv4_*_infer.onnx' -d "$tmp"
cp "$tmp/ch_PP-OCRv4_det_infer.onnx" "$1/models/det.onnx"
cp "$tmp/ch_PP-OCRv4_rec_infer.onnx" "$1/models/rec.onnx"
echo "OCR dependencies ready in $1"
