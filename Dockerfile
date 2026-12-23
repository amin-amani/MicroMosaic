FROM ubuntu:24.04
ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update && apt-get install -y --no-install-recommends \
      build-essential cmake ninja-build pkg-config libopencv-dev ca-certificates \
    && rm -rf /var/lib/apt/lists/*
WORKDIR /src
COPY CMakeLists.txt ./
COPY src ./src
COPY scripts ./scripts
COPY tests ./tests
# set --build-arg RUN_TESTS=1 to run the CTest suite during the image build
ARG RUN_TESTS=0
# set --build-arg WITH_OCR=1 for --ocr support (x86_64; downloads pinned, checksummed files during the build only)
ARG WITH_OCR=0
ENV PCB_OCR_MODELS=/usr/local/share/pcb-mosaic/ocr
RUN OCR_FLAGS="-DPCB_WITH_OCR=OFF" \
 && if [ "$WITH_OCR" = "1" ]; then \
      apt-get update && apt-get install -y --no-install-recommends curl unzip && rm -rf /var/lib/apt/lists/* \
      && sh scripts/fetch-ocr-deps.sh /opt/ocr \
      && mkdir -p "$PCB_OCR_MODELS" && cp /opt/ocr/models/*.onnx "$PCB_OCR_MODELS"/ \
      && OCR_FLAGS="-DPCB_WITH_OCR=ON -DONNXRUNTIME_ROOT=/opt/ocr/onnxruntime"; \
    fi \
 && cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release $OCR_FLAGS \
 && cmake --build build \
 && if [ "$RUN_TESTS" = "1" ]; then ctest --test-dir build --output-on-failure; fi \
 && cmake --install build --prefix /usr/local
WORKDIR /data
ENTRYPOINT ["pcb-mosaic"]
CMD ["--help"]
