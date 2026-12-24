# claude-world: a thin wrapper around CMake (see CMakeLists.txt).
#
#   make            build build/claude-world
#   make run        download missing map data, build and run
#   make assets     download missing map data only (~550 MB on disk;
#                   scripts/fetch-assets.sh --hires adds sharper imagery)
#   make test       build and run the unit tests
#   make bundle     standalone executables with all data inside, in dist/:
#                   make bundle TARGETS="windows linux macos"
#   make shaders    recompile shaders/ (first: scripts/build-shader-tools.sh)

BUILD := build/cmake
JOBS := $(shell nproc 2>/dev/null || sysctl -n hw.ncpu)
TARGETS ?= windows
# Clang is required; on Linux the default compiler is usually GCC.
CMAKE_FLAGS ?= $(if $(filter Linux,$(shell uname -s)),-DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++)

.PHONY: all run assets test bundle shaders clean

all: $(BUILD)/CMakeCache.txt
	cmake --build $(BUILD) -j $(JOBS) --target claude-world
	ln -sf cmake/claude-world build/claude-world

$(BUILD)/CMakeCache.txt:
	scripts/fetch-deps.sh
	cmake -S . -B $(BUILD) $(CMAKE_FLAGS)

run: all assets
	build/claude-world

assets:
	scripts/fetch-assets.sh

test: $(BUILD)/CMakeCache.txt
	cmake --build $(BUILD) -j $(JOBS) --target claude-world-tests
	$(BUILD)/claude-world-tests

bundle:
	scripts/bundle.sh $(TARGETS)

shaders:
	scripts/compile-shaders.py

clean:
	rm -rf $(BUILD) build/claude-world
