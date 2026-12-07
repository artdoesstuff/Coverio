cmake_minimum_required(VERSION 3.16)
project(coverio VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(Threads REQUIRED)
find_package(ZLIB REQUIRED)

add_executable(coverio
    src/main.cpp
)

target_include_directories(coverio PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_link_libraries(coverio PRIVATE
    Threads::Threads
    ZLIB::ZLIB
)

if (CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(coverio PRIVATE -O3 -Wall -Wextra -Wpedantic)
elseif (MSVC)
    target_compile_options(coverio PRIVATE /O2 /W4)
endif()
