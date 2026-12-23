cmake_minimum_required(VERSION 3.16)
project(pcb_mosaic LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

find_package(OpenCV 4 REQUIRED COMPONENTS core imgproc imgcodecs features2d calib3d flann)

add_library(pcbmosaic STATIC
  src/analysis.cpp
  src/align.cpp
  src/render.cpp
  src/diagnostics.cpp
  src/group_consensus.cpp
  src/group_bridging.cpp
  src/ocr.cpp
  src/pipeline.cpp)
target_include_directories(pcbmosaic PUBLIC src ${OpenCV_INCLUDE_DIRS})
target_link_libraries(pcbmosaic PUBLIC ${OpenCV_LIBS})
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  target_compile_options(pcbmosaic PRIVATE -Wall -Wextra -Wno-unused-parameter)
endif()

# Optional OCR (MM-016). Off by default: no extra dependency. See scripts/fetch-ocr-deps.sh.
option(PCB_WITH_OCR "Build OCR support (needs ONNX Runtime)" OFF)
set(ONNXRUNTIME_ROOT "" CACHE PATH "ONNX Runtime directory containing include/ and lib/")
if(PCB_WITH_OCR)
  find_path(ORT_INCLUDE onnxruntime_cxx_api.h HINTS "${ONNXRUNTIME_ROOT}/include" PATH_SUFFIXES onnxruntime)
  find_library(ORT_LIB onnxruntime HINTS "${ONNXRUNTIME_ROOT}/lib")
  if(NOT ORT_INCLUDE OR NOT ORT_LIB)
    message(FATAL_ERROR "PCB_WITH_OCR=ON but ONNX Runtime was not found; set -DONNXRUNTIME_ROOT=<dir>")
  endif()
  target_sources(pcbmosaic PRIVATE src/ocr_onnx.cpp)
  target_include_directories(pcbmosaic PRIVATE ${ORT_INCLUDE})
  target_link_libraries(pcbmosaic PUBLIC ${ORT_LIB})
else()
  target_sources(pcbmosaic PRIVATE src/ocr_stub.cpp)
endif()

add_executable(pcb-mosaic src/main.cpp)
target_link_libraries(pcb-mosaic PRIVATE pcbmosaic)
install(TARGETS pcb-mosaic RUNTIME DESTINATION bin)
if(PCB_WITH_OCR)
  set_target_properties(pcb-mosaic PROPERTIES INSTALL_RPATH "$ORIGIN/../lib")
  get_filename_component(ORT_LIB_DIR "${ORT_LIB}" DIRECTORY)
  file(GLOB ORT_SHARED "${ORT_LIB_DIR}/libonnxruntime.so*")
  install(FILES ${ORT_SHARED} DESTINATION lib)
endif()

option(PCB_BUILD_TESTS "Build CTest tests" ON)
if(PCB_BUILD_TESTS)
  enable_testing()
  add_executable(pcb_tests tests/test_main.cpp)
  target_link_libraries(pcb_tests PRIVATE pcbmosaic)
  foreach(t unit_math alignment_roi tiles_vs_single memory_limits pair_diagnostics pair_diagnostics_accounting pair_diagnostics_errors pair_diagnostics_preservation group_consensus_logic group_consensus_map group_consensus_output group_consensus_preservation group_bridging_validation group_bridging_map group_bridging_render ocr_geometry ocr_pipeline ocr_json ocr_models)
    add_test(NAME ${t} COMMAND pcb_tests ${t})
    set_tests_properties(${t} PROPERTIES TIMEOUT 900)
  endforeach()
  # optional: needs an OCR build and PCB_OCR_MODELS=<dir>; reported as skipped otherwise
  set_tests_properties(ocr_models PROPERTIES SKIP_RETURN_CODE 77)
endif()
