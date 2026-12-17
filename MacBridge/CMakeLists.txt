# PointLoomMacBridge: Swift interop (annotations live only here, ADR-019) and
# the MTKView-facing renderer entry point. Objective-C++ with ARC.

add_library(PointLoomMacBridge STATIC
  src/EngineHost.mm
  src/MetalViewRenderer.mm
)
target_include_directories(PointLoomMacBridge PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(PointLoomMacBridge PUBLIC PointLoomMetal PointLoomCore)
pointloom_target_defaults(PointLoomMacBridge)
# __bridge casts are C-style casts by definition.
target_compile_options(PointLoomMacBridge PRIVATE -fobjc-arc -Wno-old-style-cast)

if(POINTLOOM_BUILD_TESTS)
  add_executable(PointLoomMacBridgeTests tests/test_frame_times.cpp)
  target_link_libraries(PointLoomMacBridgeTests PRIVATE PointLoomCore PointLoomCatch2)
  target_include_directories(PointLoomMacBridgeTests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src ${CMAKE_CURRENT_SOURCE_DIR}/include)
  pointloom_target_defaults(PointLoomMacBridgeTests)
  add_test(NAME bridge_tests COMMAND PointLoomMacBridgeTests --order rand --warn NoAssertions)
endif()
