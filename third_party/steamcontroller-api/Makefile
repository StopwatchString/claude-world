CXX ?= g++
CXXFLAGS ?= -std=c++23 -O2 -Wall -Wextra -pthread -fno-exceptions
BUILD := build
GTEST_DIR := external/googletest/googletest
GTEST_CXXFLAGS := -I$(GTEST_DIR) -I$(GTEST_DIR)/include

# Platform backend: Linux hidraw, or IOKit HID on macOS. The probe/mapper tools
# read /dev/hidraw directly, so on macOS `all` builds only the library tools.
UNAME_S := $(shell uname -s)
ifeq ($(UNAME_S),Darwin)
  PLATFORM := macos
  PLATFORM_LDLIBS := -framework IOKit -framework CoreFoundation
  ALL_TOOLS := console verify
else
  PLATFORM := linux
  PLATFORM_LDLIBS :=
  ALL_TOOLS := probe console verify mapper analog trackpad haptic
endif

.PHONY: all sc-lib console probe verify mapper analog trackpad haptic test clean

all: $(ALL_TOOLS)

probe: $(BUILD)/sc-probe

$(BUILD)/sc-probe: tools/probe.cpp
	@mkdir -p $(BUILD)
	$(CXX) $(CXXFLAGS) -o $@ $<

sc-lib: $(BUILD)/libsc.a

$(BUILD)/libsc.a: src/sc.cpp src/platform/$(PLATFORM).cpp include/sc/sc.hpp \
		include/sc/platform.hpp src/protocol.hpp src/platform/platform.hpp
	@mkdir -p $(BUILD)
	$(CXX) $(CXXFLAGS) -Iinclude -c src/sc.cpp -o $(BUILD)/sc.o
	$(CXX) $(CXXFLAGS) -Iinclude -c src/platform/$(PLATFORM).cpp -o $(BUILD)/platform_$(PLATFORM).o
	$(AR) rcs $@ $(BUILD)/sc.o $(BUILD)/platform_$(PLATFORM).o

console: $(BUILD)/sc-console

$(BUILD)/sc-console: tools/console.cpp $(BUILD)/libsc.a
	$(CXX) $(CXXFLAGS) -Iinclude -o $@ tools/console.cpp $(BUILD)/libsc.a $(PLATFORM_LDLIBS)

verify: $(BUILD)/sc-verify

$(BUILD)/sc-verify: tools/verify.cpp $(BUILD)/libsc.a
	$(CXX) $(CXXFLAGS) -Iinclude -o $@ tools/verify.cpp $(BUILD)/libsc.a $(PLATFORM_LDLIBS)

mapper: $(BUILD)/sc-mapper

$(BUILD)/sc-mapper: tools/mapper.cpp
	@mkdir -p $(BUILD)
	$(CXX) $(CXXFLAGS) -o $@ tools/mapper.cpp

analog: $(BUILD)/sc-analog

$(BUILD)/sc-analog: tools/analog_probe.cpp
	@mkdir -p $(BUILD)
	$(CXX) $(CXXFLAGS) -o $@ tools/analog_probe.cpp

trackpad: $(BUILD)/sc-trackpad

$(BUILD)/sc-trackpad: tools/trackpad_probe.cpp
	@mkdir -p $(BUILD)
	$(CXX) $(CXXFLAGS) -o $@ tools/trackpad_probe.cpp

haptic: $(BUILD)/sc-haptic

$(BUILD)/sc-haptic: tools/haptic_probe.cpp
	@mkdir -p $(BUILD)
	$(CXX) $(CXXFLAGS) -o $@ tools/haptic_probe.cpp

# --- Test suite --------------------------------------------------------------
# GTest is a git submodule (external/googletest); only `make test` needs it
# populated. `all` (library + tools) stays standalone.

$(BUILD)/gtest-all.o: $(GTEST_DIR)/src/gtest-all.cc
	@mkdir -p $(BUILD)
	$(CXX) $(CXXFLAGS) $(GTEST_CXXFLAGS) -c $< -o $@

$(BUILD)/run-tests: $(wildcard tests/*.cpp) $(BUILD)/gtest-all.o $(BUILD)/libsc.a
	$(CXX) $(CXXFLAGS) -Iinclude -Isrc $(GTEST_CXXFLAGS) -o $@ \
		$(wildcard tests/*.cpp) $(BUILD)/gtest-all.o $(BUILD)/libsc.a $(PLATFORM_LDLIBS)

test: $(BUILD)/run-tests
	$(BUILD)/run-tests

clean:
	# Remove only build artifacts — never delete captures (e.g. capture.bin).
	rm -f $(BUILD)/*.o $(BUILD)/*.a $(BUILD)/sc-probe $(BUILD)/sc-console $(BUILD)/sc-verify $(BUILD)/sc-mapper $(BUILD)/sc-analog $(BUILD)/sc-trackpad $(BUILD)/sc-haptic $(BUILD)/run-tests
