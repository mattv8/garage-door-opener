#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT

for source in test/test_*/test_main.cpp; do
    echo "Running $source"
    "${CXX:-c++}" -std=c++17 -Wall -Wextra -Werror -Isrc -Iinclude "$source" -o "$build/test"
    "$build/test"
done
