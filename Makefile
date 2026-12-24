# claude-world: Metal + Steam Controller, pure C++23 (macOS only).
#
#   make            build build/claude-world
#   make run        download missing map data, build and run
#   make assets     download missing map data only (~550 MB on disk;
#                   scripts/fetch-assets.sh --hires adds sharper imagery)
#   make test       build and run the unit tests (geo, astro)
#
# The Steam Controller library is vendored; set SC_DIR to build against
# another checkout of it.

SC_DIR ?= third_party/steamcontroller-api
CXX ?= clang++
CXXFLAGS ?= -std=c++23 -O2 -g -Wall -Wextra -fno-exceptions
BUILD := build

INCLUDES := -Isrc -Ithird_party/metal-cpp -I$(SC_DIR)/include
FRAMEWORKS := -framework Foundation -framework Metal -framework QuartzCore \
	-framework AppKit -framework IOKit -framework CoreFoundation \
	-framework CoreGraphics -framework ImageIO -framework CoreText -lobjc

SRCS := $(wildcard src/*.cpp src/*/*.cpp)
OBJS := $(SRCS:src/%.cpp=$(BUILD)/obj/%.o)
DEPS := $(OBJS:.o=.d)
SC_LIB := $(SC_DIR)/build/libsc.a

# Code under test: no Metal, AppKit or controller dependencies.
TEST_SRCS := src/geo/geo.cpp src/geo/dms.cpp src/geo/elevation.cpp src/geo/country_shapes.cpp src/geo/borders.cpp src/astro/time.cpp src/astro/spk.cpp src/astro/frames.cpp \
	src/astro/sun_moon.cpp src/app/surface_camera.cpp src/app/terrain.cpp src/app/horse.cpp src/app/fish.cpp tests/tests.cpp
TEST_OBJS := $(TEST_SRCS:%.cpp=$(BUILD)/test-obj/%.o)

.PHONY: all assets run test clean FORCE

all: $(BUILD)/claude-world

$(BUILD)/claude-world: $(OBJS) $(SC_LIB)
	$(CXX) $(CXXFLAGS) -o $@ $(OBJS) $(SC_LIB) $(FRAMEWORKS)

$(BUILD)/obj/%.o: src/%.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(INCLUDES) -MMD -MP -c $< -o $@

# Delegate to the controller library's own Makefile so its rules stay in charge.
$(SC_LIB): FORCE
	$(MAKE) -C $(SC_DIR) sc-lib

assets:
	scripts/fetch-assets.sh

run: all assets
	$(BUILD)/claude-world

$(BUILD)/test-obj/%.o: %.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -Isrc -MMD -MP -c $< -o $@

$(BUILD)/tests: $(TEST_OBJS)
	$(CXX) $(CXXFLAGS) -o $@ $(TEST_OBJS)

test: $(BUILD)/tests
	$(BUILD)/tests

clean:
	rm -rf $(BUILD)

FORCE:

-include $(DEPS) $(TEST_OBJS:.o=.d)
