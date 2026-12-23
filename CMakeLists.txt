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
  src/pipeline.cpp)
target_include_directories(pcbmosaic PUBLIC src ${OpenCV_INCLUDE_DIRS})
target_link_libraries(pcbmosaic PUBLIC ${OpenCV_LIBS})
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  target_compile_options(pcbmosaic PRIVATE -Wall -Wextra -Wno-unused-parameter)
endif()

add_executable(pcb-mosaic src/main.cpp)
target_link_libraries(pcb-mosaic PRIVATE pcbmosaic)
install(TARGETS pcb-mosaic RUNTIME DESTINATION bin)

option(PCB_BUILD_TESTS "Build CTest tests" ON)
if(PCB_BUILD_TESTS)
  enable_testing()
  add_executable(pcb_tests tests/test_main.cpp)
  target_link_libraries(pcb_tests PRIVATE pcbmosaic)
  foreach(t unit_math alignment_roi tiles_vs_single memory_limits pair_diagnostics pair_diagnostics_accounting pair_diagnostics_errors pair_diagnostics_preservation group_consensus_logic group_consensus_map group_consensus_output group_consensus_preservation group_bridging_validation group_bridging_map group_bridging_render)
    add_test(NAME ${t} COMMAND pcb_tests ${t})
    set_tests_properties(${t} PROPERTIES TIMEOUT 900)
  endforeach()
endif()
