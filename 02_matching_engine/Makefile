# Matching Engine -- works out of the box on macOS and Linux.
CXX      ?= c++
CXXFLAGS ?= -std=c++17 -O2 -Wall -Wextra -Wshadow -Iinclude
LDFLAGS  ?=

BUILD := build
DEMO_SRC := src/main.cpp
TEST_SRC := $(wildcard tests/test_*.cpp)
HDRS := $(wildcard include/me/*.hpp) $(wildcard tests/*.hpp)

.PHONY: all demo test run clean
all: $(BUILD)/me_demo $(BUILD)/run_tests

$(BUILD):
	@mkdir -p $(BUILD)

$(BUILD)/me_demo: $(DEMO_SRC) $(HDRS) | $(BUILD)
	$(CXX) $(CXXFLAGS) $(DEMO_SRC) -o $@ $(LDFLAGS)

$(BUILD)/run_tests: $(TEST_SRC) $(HDRS) | $(BUILD)
	$(CXX) $(CXXFLAGS) $(TEST_SRC) -o $@ $(LDFLAGS)

demo: $(BUILD)/me_demo
run: $(BUILD)/me_demo
	./$(BUILD)/me_demo

test: $(BUILD)/run_tests
	./$(BUILD)/run_tests

clean:
	rm -rf $(BUILD)
