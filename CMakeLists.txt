cmake_minimum_required(VERSION 3.21)
project(slic_openmp LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

# Not used yet by the sequential version; the parallel versions will need it.
find_package(OpenMP REQUIRED)

add_executable(slic src/main.cpp src/slic.cpp)
target_include_directories(slic PRIVATE src)
# SYSTEM: silences the warnings of the third-party stb headers
target_include_directories(slic SYSTEM PRIVATE third_party)
target_link_libraries(slic PRIVATE OpenMP::OpenMP_CXX)
target_compile_options(slic PRIVATE -O3 -g -Wall -Wextra -fno-omit-frame-pointer -fno-math-errno)