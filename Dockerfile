FROM ubuntu:24.04
ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update && apt-get install -y --no-install-recommends \
      build-essential cmake ninja-build pkg-config libopencv-dev ca-certificates \
    && rm -rf /var/lib/apt/lists/*
WORKDIR /src
COPY CMakeLists.txt ./
COPY src ./src
COPY tests ./tests
# set --build-arg RUN_TESTS=1 to run the CTest suite during the image build
ARG RUN_TESTS=0
RUN cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release \
 && cmake --build build \
 && if [ "$RUN_TESTS" = "1" ]; then ctest --test-dir build --output-on-failure; fi \
 && cmake --install build --prefix /usr/local
WORKDIR /data
ENTRYPOINT ["pcb-mosaic"]
CMD ["--help"]
