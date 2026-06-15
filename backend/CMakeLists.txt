cmake_minimum_required(VERSION 3.20)
project(moses LANGUAGES CXX)

# Canonical C++23. Built with GCC 12 (see Makefile: GXX), whose libstdc++ has the
# C++23 library we use (std::expected, etc.). Only std::print needs GCC 14.
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Release optimisation flags. We deliberately do NOT enable -ffast-math here:
# the geo math (haversine etc.) needs IEEE-correct behaviour.
if(NOT MSVC)
    add_compile_options(
        $<$<CONFIG:Release>:-O3>
        $<$<CONFIG:Release>:-march=native>
    )
endif()

# --- Dependencies resolved by Conan ------------------------------------------
find_package(Threads REQUIRED)
find_package(spdlog CONFIG REQUIRED)
find_package(httplib CONFIG REQUIRED)
find_package(nlohmann_json CONFIG REQUIRED)
find_package(SQLite3 REQUIRED)        # conan target: SQLite::SQLite3
find_package(CURL REQUIRED)           # conan target: CURL::libcurl
find_package(protozero REQUIRED)      # conan target: protozero::protozero
find_package(ZLIB REQUIRED)           # conan target: ZLIB::ZLIB

# libosmium is header-only and not on Conan Center, so we fetch its headers at
# configure time. We only need the include tree (PBF reading uses protozero+zlib,
# both from Conan), so we Populate rather than add_subdirectory (which would try
# to build libosmium's tests/examples and hunt for optional system deps).
include(FetchContent)
FetchContent_Declare(libosmium
    GIT_REPOSITORY https://github.com/osmcode/libosmium.git
    GIT_TAG v2.20.0
    GIT_SHALLOW TRUE
)
FetchContent_GetProperties(libosmium)
if(NOT libosmium_POPULATED)
    FetchContent_Populate(libosmium)
endif()

# --- moses_lib: every module compiles into one static library ----------------
# We glob so newly added .cpp files are picked up without editing this file.
# CONFIGURE_DEPENDS makes CMake re-glob when the source set changes.
file(GLOB_RECURSE MOSES_LIB_SOURCES CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/src/*.cpp)
list(REMOVE_ITEM MOSES_LIB_SOURCES ${CMAKE_SOURCE_DIR}/src/main.cpp)

add_library(moses_lib STATIC ${MOSES_LIB_SOURCES})
target_include_directories(moses_lib PUBLIC ${CMAKE_SOURCE_DIR}/include)
target_link_libraries(moses_lib PUBLIC
    spdlog::spdlog
    httplib::httplib
    nlohmann_json::nlohmann_json
    SQLite::SQLite3
    CURL::libcurl
    protozero::protozero
    ZLIB::ZLIB
    Threads::Threads
)
# Header-only libosmium include tree (fetched above).
target_include_directories(moses_lib PUBLIC ${libosmium_SOURCE_DIR}/include)
target_compile_features(moses_lib PUBLIC cxx_std_23)

# --- moses_server: the runnable API binary -----------------------------------
add_executable(moses_server ${CMAKE_SOURCE_DIR}/src/main.cpp)
target_link_libraries(moses_server PRIVATE moses_lib)

# --- tests -------------------------------------------------------------------
enable_testing()
add_subdirectory(tests)
