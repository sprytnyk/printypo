#!/bin/sh
set -u

build_dir=${PRINTYPO_TIDY_BUILD_DIR:-build/dev}
if ! command -v clang-tidy >/dev/null 2>&1; then
    printf '%s\n' 'Install clang-tidy to run the advisory C++ check.'
    exit 0
fi
if [ ! -f "$build_dir/compile_commands.json" ]; then
    printf '%s\n' 'Run cmake --preset dev to generate the compilation database.'
    exit 0
fi

for source do
    if ! clang-tidy -p "$build_dir" "$source"; then
        printf 'clang-tidy could not finish checking %s\n' "$source" >&2
    fi
done
