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
RPATH := -Wl,-rpath,'$$ORIGIN'

# ---------------------------------------------------------------- io library
IO_SRC := src/io_object.cpp src/posix.cpp
IO_OBJ := $(patsubst src/%.cpp,build/%.o,$(IO_SRC))
LIB_IO := build/libfkcpp-io.so

# --------------------------------------------------------------- term library
TERM_SRC := src/unicode.cpp src/keys.cpp src/editor.cpp \
            src/terminal_state.cpp src/color.cpp src/terminal.cpp src/edit_window.cpp
TERM_OBJ := $(patsubst src/%.cpp,build/%.o,$(TERM_SRC))
LIB_TERM := build/libfkcpp-term.so

all: $(LIB_IO) $(LIB_TERM)

$(LIB_IO): $(IO_OBJ)
	$(CXX) $(LDFLAGS_LIB) -o $@ $^

$(LIB_TERM): $(TERM_OBJ) $(LIB_IO)
	$(CXX) $(LDFLAGS_LIB) -o $@ $(TERM_OBJ) -Lbuild -lfkcpp-io -licuuc -licui18n $(RPATH)

# Object rule (shared by both libraries).
build/%.o: src/%.cpp | build
	$(CXX) $(CXXFLAGS) -c $< -o $@

build:
	mkdir -p build

clean:
	rm -rf build

# Posix layer unit tests (standalone test file in tests/)
test_posix: build/test_posix
	./build/test_posix

build/test_posix: tests/test_posix.cpp $(LIB_IO) | build
	$(CXX) $(STD) $(WARN) $(OPT) $(INCLUDE) -o $@ $< -Lbuild -lfkcpp-io $(ICU_LDFLAGS) $(RPATH)

# Io layer unit tests (TTY checks self-skip; run under `script` for TTY)
test_io: build/test_io
	./build/test_io

build/test_io: tests/test_io.cpp $(LIB_IO) | build
	$(CXX) $(STD) $(WARN) $(OPT) $(INCLUDE) -o $@ $< -Lbuild -lfkcpp-io $(ICU_LDFLAGS) $(RPATH)

# Events & jobs unit tests (load_file, per-fd data map, job identity).
test_events: build/test_events
	./build/test_events

build/test_events: tests/test_events.cpp $(LIB_IO) | build
	$(CXX) $(STD) $(WARN) $(OPT) $(INCLUDE) -o $@ $< -Lbuild -lfkcpp-io $(ICU_LDFLAGS) $(RPATH)

# Test: I/O and terminal functionality
test_io_terminal: build/test_io_terminal
	./build/test_io_terminal

build/test_io_terminal: examples/test_io_terminal.cpp $(LIB_IO) $(LIB_TERM) | build
	$(CXX) $(STD) $(WARN) $(OPT) $(INCLUDE) -o $@ $< -Lbuild -lfkcpp-io -lfkcpp-term $(ICU_LDFLAGS) $(RPATH)

# Smoke test: minimal program that exercises the io_object.
smoke_io: build/smoke_io
	./build/smoke_io

build/smoke_io: examples/smoke_io.cpp $(LIB_IO) | build
	$(CXX) $(STD) $(WARN) $(OPT) $(INCLUDE) -o $@ $< -Lbuild -lfkcpp-io $(ICU_LDFLAGS) $(RPATH)

# Char width test (uses text_util + ICU)
test_char_width: build/test_char_width
	./build/test_char_width

build/test_char_width: examples/test_char_width.cpp $(LIB_TERM) | build
	$(CXX) $(STD) $(WARN) $(OPT) $(INCLUDE) -o $@ $< -Lbuild -lfkcpp-io -lfkcpp-term $(ICU_LDFLAGS) $(RPATH)

# Key scanner test (reads length-prefixed input, outputs parsed events)
keyscan_check: build/keyscan_check
	./build/keyscan_check

build/keyscan_check: examples/keyscan_check.cpp $(LIB_TERM) | build
	$(CXX) $(STD) $(WARN) $(OPT) $(INCLUDE) -o $@ $< -Lbuild -lfkcpp-io -lfkcpp-term $(ICU_LDFLAGS) $(RPATH)

# Editor test (unit tests)
test_editor: build/test_editor
	./build/test_editor

build/test_editor: examples/test_editor.cpp $(LIB_TERM) | build
	$(CXX) $(STD) $(WARN) $(OPT) $(INCLUDE) -o $@ $< -Lbuild -lfkcpp-io -lfkcpp-term $(ICU_LDFLAGS) $(RPATH)

# Terminal editor test (uses Terminal + EditWindow widgets)
test_terminal_editor: build/test_terminal_editor
	./build/test_terminal_editor

build/test_terminal_editor: examples/test_terminal_editor.cpp $(LIB_TERM) | build
	$(CXX) $(STD) $(WARN) $(OPT) $(INCLUDE) -o $@ $< -Lbuild -lfkcpp-io -lfkcpp-term $(ICU_LDFLAGS) $(RPATH)

# Editor test (interactive demo)
test_editor_interactive: build/test_editor_interactive
	./build/test_editor_interactive

build/test_editor_interactive: examples/test_editor_interactive.cpp $(LIB_TERM) | build
	$(CXX) $(STD) $(WARN) $(OPT) $(INCLUDE) -o $@ $< -Lbuild -lfkcpp-io -lfkcpp-term $(ICU_LDFLAGS) $(RPATH)

# Differential harness for editor state comparison (driven by test/difftest.py)
difftest_editor: build/difftest_editor
build/difftest_editor: examples/difftest_editor.cpp $(LIB_TERM) | build
	$(CXX) $(STD) $(WARN) $(OPT) $(INCLUDE) -o $@ $< -Lbuild -lfkcpp-io -lfkcpp-term $(ICU_LDFLAGS) $(RPATH)

.PHONY: all clean test_posix test_io test_events smoke_io test_char_width keyscan_check test_editor test_editor_interactive test_terminal_editor test_io_terminal difftest_editor