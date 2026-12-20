#!/bin/sh
# Check that all source files are properly formatted according to .clang-format
set -e

for f in examples/*.cpp tests/*.cpp src/*.cpp src/wm/*.cpp include/fkcpp/*.hpp include/fkcpp/wm/*.hpp; do
    [ -f "$f" ] || continue
    if ! clang-format --dry-run -Werror "$f" 2>/dev/null; then
        echo "NOT FORMATTED: $f" >&2
        exit 1
    fi
done

echo 'all files formatted'
