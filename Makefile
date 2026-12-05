# Convenience build for environments without CMake. CMake is the canonical
# build system (see CMakeLists.txt); this Makefile mirrors its flags.

CXX       ?= c++
BUILD     ?= build/make
MODE      ?= release

WARNINGS  := -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion \
             -Wnon-virtual-dtor -Wold-style-cast -Wcast-align -Wunused \
             -Woverloaded-virtual -Wnull-dereference -Wdouble-promotion \
             -Wimplicit-fallthrough -Werror
CXXFLAGS  += -std=c++23 $(WARNINGS) -Iinclude -MMD -MP

ifeq ($(MODE),release)
  CXXFLAGS += -O3 -DNDEBUG
else ifeq ($(MODE),asan)
  CXXFLAGS += -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer
  LDFLAGS  += -fsanitize=address,undefined
else ifeq ($(MODE),tsan)
  CXXFLAGS += -O1 -g -fsanitize=thread
  LDFLAGS  += -fsanitize=thread
else
  CXXFLAGS += -O0 -g
endif

OUT       := $(BUILD)/$(MODE)
LIB_SRCS  := $(wildcard src/*.cpp)
TEST_SRCS := $(wildcard tests/*.cpp)
LIB_OBJS  := $(LIB_SRCS:%.cpp=$(OUT)/%.o)
TEST_OBJS := $(TEST_SRCS:%.cpp=$(OUT)/%.o)
CLI_OBJS  := $(OUT)/apps/cli/main.o
BENCH_OBJS:= $(OUT)/bench/bench_main.o

.PHONY: all test bench clean
all: $(OUT)/ferrite-cli $(OUT)/ferrite-tests $(OUT)/ferrite-bench

$(OUT)/libferrite.a: $(LIB_OBJS)
	ar rcs $@ $^

$(OUT)/ferrite-cli: $(CLI_OBJS) $(OUT)/libferrite.a
	$(CXX) $(CXXFLAGS) $^ $(LDFLAGS) -o $@

$(OUT)/ferrite-tests: $(TEST_OBJS) $(OUT)/libferrite.a
	$(CXX) $(CXXFLAGS) $^ $(LDFLAGS) -o $@

$(OUT)/ferrite-bench: $(BENCH_OBJS) $(OUT)/libferrite.a
	$(CXX) $(CXXFLAGS) $^ $(LDFLAGS) -o $@

$(OUT)/%.o: %.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -c $< -o $@

test: $(OUT)/ferrite-tests
	$(OUT)/ferrite-tests

bench: $(OUT)/ferrite-bench
	$(OUT)/ferrite-bench

clean:
	rm -rf build

-include $(LIB_OBJS:.o=.d) $(TEST_OBJS:.o=.d) $(CLI_OBJS:.o=.d) $(BENCH_OBJS:.o=.d)
