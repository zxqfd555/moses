# Build orchestration for the moses backend (mirrors ../proust).
#
# Dependencies are resolved with Conan; configuration and compilation go through
# the CMake presets that Conan generates. The toolchain (cmake, conan, ninja) is
# expected on PATH (e.g. pip --user install into ~/.local/bin).
#
#   make build     build the Release moses_server binary
#   make run       build + run the server (serves the API on :8080)
#   make debug     build the Debug configuration
#   make test      build the tests under Debug + sanitizers and run them
#   make clean     remove the build/ tree
#   make prepare-france   one-time: download + tile the map into a packed store
#                         (override: make prepare-france REGION=ile-de-france)

SHELL := /bin/bash
export PATH := $(HOME)/.local/bin:$(PATH)

JOBS ?= $(shell nproc)

# Region to pre-tile for `make prepare-france` (any Geofabrik id; default all France).
REGION ?= france

# Compiler version. We use GCC 12 for canonical C++23 (g++ 11's libstdc++ is too
# old). Install it once with:  sudo apt install g++-12
# Bump this (and reinstall) to move to a newer GCC later, e.g.  make GXX=14 ...
GXX ?= 12
export CC := gcc-$(GXX)
export CXX := g++-$(GXX)

SRC_DIR := $(CURDIR)
BUILD_DEBUG := $(SRC_DIR)/build/Debug
BUILD_RELEASE := $(SRC_DIR)/build/Release

# C++23 is enforced for the dependencies too, so their ABI matches the project.
# compiler.version + compiler_executables keep Conan-built deps on the same GCC.
CONAN_FLAGS := -s compiler.version=$(GXX) -s compiler.cppstd=23 --build=missing \
	-c tools.build:compiler_executables='{"c":"gcc-$(GXX)","cpp":"g++-$(GXX)"}'

DEBUG_TOOLCHAIN := $(BUILD_DEBUG)/generators/conan_toolchain.cmake
RELEASE_TOOLCHAIN := $(BUILD_RELEASE)/generators/conan_toolchain.cmake

.DEFAULT_GOAL := build
.PHONY: build run debug release test clean prepare-france

build: release

release: $(RELEASE_TOOLCHAIN)
	cmake --preset conan-release
	cmake --build $(BUILD_RELEASE) --target moses_server -j$(JOBS)

debug: $(DEBUG_TOOLCHAIN)
	cmake --preset conan-debug
	cmake --build $(BUILD_DEBUG) -j$(JOBS)

# Run the server from the backend directory so it finds config/scoring.json and
# writes the OSM shard cache into ./maps_cache.
run: release
	$(BUILD_RELEASE)/moses_server

# The tests target carries the sanitizer flags (see tests/CMakeLists.txt);
# building it under Debug keeps asserts live.
test: $(DEBUG_TOOLCHAIN)
	cmake --preset conan-debug
	cmake --build $(BUILD_DEBUG) --target tests -j$(JOBS)
	ctest --test-dir $(BUILD_DEBUG) --output-on-failure -j$(JOBS)

clean:
	rm -rf $(SRC_DIR)/build

# One-time on a fresh server: build, then download + tile a region into a packed
# binary store (maps_cache/<region>_pack.{dat,sqlite}). The server then runs with
# MOSES_TILE_PACK pointed at it — no per-search download/extract/parse. The script
# carries the resource notes and env knobs (MOSES_PREPARE_BATCH, etc.).
prepare-france:
	REGION=$(REGION) tools/prepare-france.sh

# Conan install is re-run only when the recipe changes; it writes the toolchain
# file and the CMake preset consumed above.
$(DEBUG_TOOLCHAIN): conanfile.txt
	conan install $(SRC_DIR) -s build_type=Debug $(CONAN_FLAGS)

$(RELEASE_TOOLCHAIN): conanfile.txt
	conan install $(SRC_DIR) -s build_type=Release $(CONAN_FLAGS)
