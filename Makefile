# fkcpp build system
#
# Builds shared libraries (libfkcpp-io.so, libfkcpp-term.so) and test binaries.
# Uses the gcc+clang intersection; -std=c++2b on current toolchain, switch to
# -std=c++23 on Mint 27 (gcc 15 / clang 21).

CXX      := g++
STD      := -std=c++2b
WARN     := -Wall -Wextra -Werror
PIC      := -fPIC
OPT      := -O2
INCLUDE  := -Iinclude

# ICU for Unicode handling (fkcpp-term only)
ICU_CXXFLAGS := $(shell pkg-config --cflags icu-uc icu-io 2>/dev/null || echo "")
ICU_LDFLAGS  := $(shell pkg-config --libs icu-uc icu-io 2>/dev/null || echo "-licuuc -licui18n")

CXXFLAGS := $(STD) $(WARN) $(PIC) $(OPT) $(INCLUDE) $(ICU_CXXFLAGS)

LDFLAGS_LIB := -shared

# ---------------------------------------------------------------- io library
IO_OBJ := build/io_object.o
LIB_IO := build/libfkcpp-io.so

# --------------------------------------------------------------- term library
TERM_SRC := src/utf8_util.cpp src/text_util.cpp src/keys.cpp
TERM_OBJ := $(patsubst src/%.cpp,build/%.o,$(TERM_SRC))
LIB_TERM := build/libfkcpp-term.so

all: $(LIB_IO) $(LIB_TERM)

$(LIB_IO): $(IO_OBJ)
	$(CXX) $(LDFLAGS_LIB) -o $@ $^

$(LIB_TERM): $(TERM_OBJ)
	$(CXX) $(LDFLAGS_LIB) -o $@ $^ -licuuc -licui18n

# Object rule (shared by both libraries).
build/%.o: src/%.cpp | build
	$(CXX) $(CXXFLAGS) -c $< -o $@

build:
	mkdir -p build

clean:
	rm -rf build

# Smoke test: minimal program that exercises the io_object.
smoke_io: build/smoke_io
	LD_LIBRARY_PATH=build ./build/smoke_io

build/smoke_io: examples/smoke_io.cpp $(LIB_IO) | build
	$(CXX) $(STD) $(WARN) $(OPT) $(INCLUDE) -o $@ $< -Lbuild -lfkcpp-io $(ICU_LDFLAGS)

# Char width test (uses text_util + ICU)
test_char_width: build/test_char_width
	LD_LIBRARY_PATH=build ./build/test_char_width

build/test_char_width: examples/test_char_width.cpp $(LIB_TERM) | build
	$(CXX) $(STD) $(WARN) $(OPT) $(INCLUDE) -o $@ $< -Lbuild -lfkcpp-term $(ICU_LDFLAGS)

# Key scanner test (reads length-prefixed input, outputs parsed events)
keyscan_check: build/keyscan_check
	LD_LIBRARY_PATH=build ./build/keyscan_check

build/keyscan_check: examples/keyscan_check.cpp $(LIB_TERM) | build
	$(CXX) $(STD) $(WARN) $(OPT) $(INCLUDE) -o $@ $< -Lbuild -lfkcpp-term $(ICU_LDFLAGS)

.PHONY: all clean smoke_io test_char_width keyscan_check
