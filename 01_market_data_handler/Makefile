# Market-Data Handler -- works out of the box on macOS and Linux.
CXX      ?= c++
CXXFLAGS ?= -std=c++17 -O2 -Wall -Wextra -Wshadow -pthread -Iinclude
LDFLAGS  ?= -pthread

BUILD := build
DEMO_SRC := src/main.cpp
TEST_SRC := $(wildcard tests/test_*.cpp)
HDRS := $(wildcard include/mdh/*.hpp) $(wildcard tests/*.hpp)

.PHONY: all demo test run clean
all: $(BUILD)/mdh_demo $(BUILD)/run_tests

$(BUILD):
	@mkdir -p $(BUILD)

$(BUILD)/mdh_demo: $(DEMO_SRC) $(HDRS) | $(BUILD)
	$(CXX) $(CXXFLAGS) $(DEMO_SRC) -o $@ $(LDFLAGS)

$(BUILD)/run_tests: $(TEST_SRC) $(HDRS) | $(BUILD)
	$(CXX) $(CXXFLAGS) $(TEST_SRC) -o $@ $(LDFLAGS)

demo: $(BUILD)/mdh_demo
run: $(BUILD)/mdh_demo
	./$(BUILD)/mdh_demo

test: $(BUILD)/run_tests
	./$(BUILD)/run_tests

clean:
	rm -rf $(BUILD)
