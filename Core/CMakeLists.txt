# PointloomCore: pure C++20 core. No Apple SDK, no Swift, no GPU API, no GCD.
# Can be configured on its own:  cmake -S Core -B build-core-only
cmake_minimum_required(VERSION 3.24)

include(${CMAKE_CURRENT_LIST_DIR}/cmake/PointloomSettings.cmake)

project(PointloomCore LANGUAGES C CXX)

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
find_package(Threads REQUIRED)

# ---- Library -----------------------------------------------------------------

add_library(PointloomCore STATIC
  src/backend/HeapAllocator.cpp
  src/camera/Camera.cpp
  src/data/Stats.cpp
  src/data/SyntheticCloud.cpp
  src/facade/Engine.cpp
  src/facade/EngineImpl.cpp
  src/runtime/TaskRunner.cpp
)
target_include_directories(PointloomCore
  PUBLIC  ${CMAKE_CURRENT_SOURCE_DIR}/include
  PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_include_directories(PointloomCore SYSTEM PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/third_party/fast_float/include)
target_link_libraries(PointloomCore PUBLIC Threads::Threads)
pointloom_target_defaults(PointloomCore)

# Internal headers (src/) for tools and tests that exercise core internals.
add_library(PointloomCoreInternal INTERFACE)
target_include_directories(PointloomCoreInternal INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(PointloomCoreInternal INTERFACE PointloomCore)

# ---- Tools ---------------------------------------------------------------------

if(POINTLOOM_BUILD_TOOLS)
  add_executable(cloudinfo tools/cloudinfo.cpp)
  target_link_libraries(cloudinfo PRIVATE PointloomCoreInternal)
  pointloom_target_defaults(cloudinfo)
endif()

# ---- Tests ---------------------------------------------------------------------

if(POINTLOOM_BUILD_TESTS)
  enable_testing()

  if(NOT TARGET PointloomCatch2)
    add_library(PointloomCatch2 STATIC third_party/catch2/catch_amalgamated.cpp)
    target_include_directories(PointloomCatch2 SYSTEM PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/third_party/catch2)
    target_compile_features(PointloomCatch2 PUBLIC cxx_std_20)
    if(POINTLOOM_ASAN)
      target_compile_options(PointloomCatch2 PUBLIC -fsanitize=address -fno-omit-frame-pointer)
      target_link_options(PointloomCatch2 PUBLIC -fsanitize=address)
    endif()
  endif()

  add_executable(PointloomCoreTests
    tests/test_camera.cpp
    tests/test_engine.cpp
    tests/test_render_snapshot.cpp
    tests/test_runtime.cpp
    tests/test_stats.cpp
    tests/test_synthetic.cpp
  )
  target_link_libraries(PointloomCoreTests PRIVATE PointloomCoreInternal PointloomCatch2)
  pointloom_target_defaults(PointloomCoreTests)

  add_test(NAME core_unit_tests COMMAND PointloomCoreTests --order rand --warn NoAssertions)

  # The purity check is part of the test suite (SPEC 10).
  get_filename_component(POINTLOOM_REPO_ROOT ${CMAKE_CURRENT_SOURCE_DIR} DIRECTORY)
  add_test(NAME core_purity
    COMMAND bash ${POINTLOOM_REPO_ROOT}/scripts/check_core_purity.sh ${CMAKE_CURRENT_SOURCE_DIR})
  add_test(NAME core_purity_selftest
    COMMAND bash ${POINTLOOM_REPO_ROOT}/scripts/test_check_core_purity.sh)
endif()
