# world-renderer: Metal + Steam Controller, pure C++23 (macOS only).
#
#   make            build build/world-renderer
#   make run        build and run
#   make test       build and run the unit tests (geo, astro)
#
# The Steam Controller library is built from its own repo, kept separate:
# override SC_DIR if it lives elsewhere (default: ~/dev/steamcontroller-api).

SC_DIR ?= $(HOME)/dev/steamcontroller-api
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

.PHONY: all run test clean FORCE

all: $(BUILD)/world-renderer

$(BUILD)/world-renderer: $(OBJS) $(SC_LIB)
	$(CXX) $(CXXFLAGS) -o $@ $(OBJS) $(SC_LIB) $(FRAMEWORKS)

$(BUILD)/obj/%.o: src/%.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(INCLUDES) -MMD -MP -c $< -o $@

# Delegate to the controller repo's own Makefile so its rules stay in charge.
$(SC_LIB): FORCE
	$(MAKE) -C $(SC_DIR) sc-lib

run: all
	$(BUILD)/world-renderer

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
