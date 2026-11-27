# Shared compiler settings for every Pointloom CMake target.
# Included by the top-level CMakeLists.txt and by Core/CMakeLists.txt when the
# core is configured on its own. Must be included BEFORE project() so the
# architecture and deployment target are applied to compiler detection.

include_guard(GLOBAL)

# Apple Silicon only (see docs/adr/ADR-020). The App's project.yml uses the same
# architecture and deployment target so all objects linked into the App agree.
if(NOT DEFINED CMAKE_OSX_ARCHITECTURES OR CMAKE_OSX_ARCHITECTURES STREQUAL "")
  set(CMAKE_OSX_ARCHITECTURES "arm64" CACHE STRING "Target architectures" FORCE)
endif()
if(NOT DEFINED CMAKE_OSX_DEPLOYMENT_TARGET OR CMAKE_OSX_DEPLOYMENT_TARGET STREQUAL "")
  set(CMAKE_OSX_DEPLOYMENT_TARGET "15.0" CACHE STRING "Minimum macOS version" FORCE)
endif()

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE "RelWithDebInfo" CACHE STRING "Build type" FORCE)
endif()

option(POINTLOOM_ASAN "Build with AddressSanitizer" OFF)
option(POINTLOOM_WERROR "Treat compiler warnings in Pointloom code as errors" OFF)
option(POINTLOOM_BUILD_TESTS "Build unit tests" ON)
option(POINTLOOM_BUILD_TOOLS "Build command-line tools" ON)

# Applies the project's warning and sanitizer flags to one of our own targets.
# Third-party code is compiled without these flags.
function(pointloom_target_defaults target)
  target_compile_features(${target} PUBLIC cxx_std_20)
  set_target_properties(${target} PROPERTIES
    CXX_STANDARD 20
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF)
  target_compile_options(${target} PRIVATE
    -Wall -Wextra -Wpedantic -Wshadow -Wnon-virtual-dtor -Wold-style-cast
    -Wimplicit-fallthrough -Wno-unused-parameter)
  if(POINTLOOM_WERROR)
    target_compile_options(${target} PRIVATE -Werror)
  endif()
  if(POINTLOOM_ASAN)
    target_compile_options(${target} PUBLIC -fsanitize=address -fno-omit-frame-pointer)
    target_link_options(${target} PUBLIC -fsanitize=address)
  endif()
endfunction()
