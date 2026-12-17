# PointLoom: core + Metal backend + macOS bridge.
#   cmake -S . -B build -DCMAKE_BUILD_TYPE=RelWithDebInfo
#   cmake --build build -j && ctest --test-dir build --output-on-failure
# The App itself is built by Xcode (project.yml), which calls
# scripts/xcode_build_native.sh to build these libraries with CMake.
cmake_minimum_required(VERSION 3.24)

include(${CMAKE_CURRENT_LIST_DIR}/Core/cmake/PointLoomSettings.cmake)

project(PointLoom LANGUAGES C CXX OBJCXX)

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
if(POINTLOOM_BUILD_TESTS)
  enable_testing()
endif()

add_subdirectory(Core)
add_subdirectory(Metal)
add_subdirectory(MacBridge)
