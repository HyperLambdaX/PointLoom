# PointLoomCore: pure C++20 core. No Apple SDK, no Swift, no GPU API, no GCD.
# Can be configured on its own:  cmake -S Core -B build-core-only
cmake_minimum_required(VERSION 3.24)

include(${CMAKE_CURRENT_LIST_DIR}/cmake/PointLoomSettings.cmake)

project(PointLoomCore LANGUAGES C CXX)

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
find_package(Threads REQUIRED)

# ---- Library -----------------------------------------------------------------

add_library(PointLoomCore STATIC
  src/backend/HeapAllocator.cpp
  src/camera/Camera.cpp
  src/data/Dataset.cpp
  src/data/IndexMap.cpp
  src/data/LabelHistogram.cpp
  src/data/Stats.cpp
  src/data/SyntheticCloud.cpp
  src/facade/Engine.cpp
  src/facade/EngineImpl.cpp
  src/facade/EngineInput.cpp
  src/facade/EngineLoading.cpp
  src/facade/EngineOverlay.cpp
  src/facade/EnginePicking.cpp
  src/facade/EngineView.cpp
  src/facade/EngineWorkspace.cpp
  src/input/KeyMapping.cpp
  src/io/FileAccess.cpp
  src/io/Lzf.cpp
  src/io/CloudDecoder.cpp
  src/io/CloudHeader.cpp
  src/io/CoordinateSystem.cpp
  src/io/LasHeader.cpp
  src/io/PcdHeader.cpp
  src/io/ReadError.cpp
  src/io/RecordReader.cpp
  src/loading/CloudCache.cpp
  src/loading/MemoryLedger.cpp
  src/render/ColorTables.cpp
  src/render/Overlay.cpp
  src/runtime/TaskRunner.cpp
  src/workspace/NaturalSort.cpp
  src/workspace/Scanner.cpp
  src/workspace/Search.cpp
  src/workspace/Workspace.cpp
)
target_include_directories(PointLoomCore
  PUBLIC  ${CMAKE_CURRENT_SOURCE_DIR}/include
  PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_include_directories(PointLoomCore SYSTEM PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/third_party/fast_float/include
  ${CMAKE_CURRENT_SOURCE_DIR}/third_party/turbo)
target_link_libraries(PointLoomCore PUBLIC Threads::Threads)
pointloom_target_defaults(PointLoomCore)

# Internal headers (src/) for tools and tests that exercise core internals.
add_library(PointLoomCoreInternal INTERFACE)
target_include_directories(PointLoomCoreInternal INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(PointLoomCoreInternal INTERFACE PointLoomCore)

# ---- Tools ---------------------------------------------------------------------

if(POINTLOOM_BUILD_TOOLS)
  add_executable(cloudinfo tools/cloudinfo.cpp)
  target_link_libraries(cloudinfo PRIVATE PointLoomCoreInternal)
  pointloom_target_defaults(cloudinfo)
endif()

# ---- Tests ---------------------------------------------------------------------

if(POINTLOOM_BUILD_TESTS)
  enable_testing()

  if(NOT TARGET PointLoomCatch2)
    add_library(PointLoomCatch2 STATIC third_party/catch2/catch_amalgamated.cpp)
    target_include_directories(PointLoomCatch2 SYSTEM PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/third_party/catch2)
    target_compile_features(PointLoomCatch2 PUBLIC cxx_std_20)
    if(POINTLOOM_ASAN)
      target_compile_options(PointLoomCatch2 PUBLIC -fsanitize=address -fno-omit-frame-pointer)
      target_link_options(PointLoomCatch2 PUBLIC -fsanitize=address)
    endif()
  endif()

  # liblzf: the reference LZF compressor, used by tests only (SPEC 4).
  add_library(PointLoomLzfReference STATIC third_party/liblzf/lzf_c.c third_party/liblzf/lzf_d.c)
  target_include_directories(PointLoomLzfReference SYSTEM PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/third_party/liblzf)
  target_compile_options(PointLoomLzfReference PRIVATE -w)
  if(POINTLOOM_ASAN)
    target_compile_options(PointLoomLzfReference PUBLIC -fsanitize=address -fno-omit-frame-pointer)
    target_link_options(PointLoomLzfReference PUBLIC -fsanitize=address)
  endif()

  # Test-only PCD writer and helpers.
  add_library(PointLoomTestSupport STATIC tests/support/PcdTestWriter.cpp tests/support/LasTestWriter.cpp)
  target_include_directories(PointLoomTestSupport PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/tests)
  target_link_libraries(PointLoomTestSupport PUBLIC PointLoomCoreInternal PointLoomLzfReference)
  pointloom_target_defaults(PointLoomTestSupport)

  add_executable(PointLoomCoreTests
    tests/test_camera.cpp
    tests/test_color.cpp
    tests/test_crs.cpp
    tests/test_dataset.cpp
    tests/test_engine.cpp
    tests/test_key_mapping.cpp
    tests/test_las.cpp
    tests/test_las_engine.cpp
    tests/test_las_fixtures.cpp
    tests/test_loading.cpp
    tests/test_lzf.cpp
    tests/test_navigation.cpp
    tests/test_overlay.cpp
    tests/test_pcd_decode.cpp
    tests/test_pcd_fixtures.cpp
    tests/test_pcd_header.cpp
    tests/test_pcd_pcl_differences.cpp
    tests/test_pcd_precision.cpp
    tests/test_pcd_robustness.cpp
    tests/test_picking.cpp
    tests/test_render_snapshot.cpp
    tests/test_runtime.cpp
    tests/test_settings.cpp
    tests/test_stats.cpp
    tests/test_synthetic.cpp
    tests/test_view.cpp
    tests/test_workspace.cpp
  )
  target_link_libraries(PointLoomCoreTests PRIVATE PointLoomCoreInternal PointLoomTestSupport PointLoomCatch2)
  target_compile_definitions(PointLoomCoreTests PRIVATE
    POINTLOOM_FIXTURES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures")
  pointloom_target_defaults(PointLoomCoreTests)

  add_test(NAME core_unit_tests COMMAND PointLoomCoreTests --order rand --warn NoAssertions)

  # Writes large synthetic PCD files for performance measurements.
  add_executable(pcdgen tests/tools/pcdgen.cpp)
  target_link_libraries(pcdgen PRIVATE PointLoomTestSupport)
  pointloom_target_defaults(pcdgen)

  # The purity check is part of the test suite (SPEC 10).
  get_filename_component(POINTLOOM_REPO_ROOT ${CMAKE_CURRENT_SOURCE_DIR} DIRECTORY)
  add_test(NAME core_purity
    COMMAND bash ${POINTLOOM_REPO_ROOT}/scripts/check_core_purity.sh ${CMAKE_CURRENT_SOURCE_DIR})
  add_test(NAME core_purity_selftest
    COMMAND bash ${POINTLOOM_REPO_ROOT}/scripts/test_check_core_purity.sh)
endif()
