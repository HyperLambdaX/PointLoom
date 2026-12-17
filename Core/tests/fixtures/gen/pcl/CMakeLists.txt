# One-off generator for the PCL fixtures in Core/tests/fixtures/pcl/.
# Not part of the main build and not run in CI: PCL is only a fixture tool,
# never a PointLoom dependency (SPEC 4). See Core/tests/fixtures/README.md.
cmake_minimum_required(VERSION 3.20)
project(PointLoomPclFixtures LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(PCL REQUIRED COMPONENTS common io)

add_executable(gen_pcl_fixtures gen_pcl_fixtures.cpp)
target_include_directories(gen_pcl_fixtures PRIVATE ${PCL_INCLUDE_DIRS})
target_compile_definitions(gen_pcl_fixtures PRIVATE ${PCL_DEFINITIONS})
target_link_libraries(gen_pcl_fixtures PRIVATE ${PCL_LIBRARIES})
