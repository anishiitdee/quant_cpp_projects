# Order Gateway -- works out of the box on macOS and Linux.
CXX      ?= c++
CXXFLAGS ?= -std=c++17 -O2 -Wall -Wextra -Wshadow -pthread -Iinclude
LDFLAGS  ?= -pthread

BUILD := build
DEMO_SRC := src/main.cpp
TEST_SRC := $(wildcard tests/test_*.cpp)
HDRS := $(wildcard include/gw/*.hpp) $(wildcard tests/*.hpp)

.PHONY: all demo test run clean
all: $(BUILD)/gw_demo $(BUILD)/run_tests

$(BUILD):
	@mkdir -p $(BUILD)

$(BUILD)/gw_demo: $(DEMO_SRC) $(HDRS) | $(BUILD)
	$(CXX) $(CXXFLAGS) $(DEMO_SRC) -o $@ $(LDFLAGS)

$(BUILD)/run_tests: $(TEST_SRC) $(HDRS) | $(BUILD)
	$(CXX) $(CXXFLAGS) $(TEST_SRC) -o $@ $(LDFLAGS)

demo: $(BUILD)/gw_demo
run: $(BUILD)/gw_demo
	./$(BUILD)/gw_demo

test: $(BUILD)/run_tests
	./$(BUILD)/run_tests

clean:
	rm -rf $(BUILD)
