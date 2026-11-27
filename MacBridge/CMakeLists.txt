# PointloomMacBridge: Swift interop (annotations live only here, ADR-019) and
# the MTKView-facing renderer entry point. Objective-C++ with ARC.

add_library(PointloomMacBridge STATIC
  src/EngineHost.mm
  src/MetalViewRenderer.mm
)
target_include_directories(PointloomMacBridge PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(PointloomMacBridge PUBLIC PointloomMetal PointloomCore)
pointloom_target_defaults(PointloomMacBridge)
# __bridge casts are C-style casts by definition.
target_compile_options(PointloomMacBridge PRIVATE -fobjc-arc -Wno-old-style-cast)
