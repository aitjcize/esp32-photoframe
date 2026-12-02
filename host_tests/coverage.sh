#!/usr/bin/env bash
# Build the host tests with clang source-based coverage, run them, and print
# a per-file line/branch coverage summary for the firmware sources they build.
#
# Usage: host_tests/coverage.sh [build-dir]
#   build-dir defaults to host_tests/build/coverage (under the ignored build/).
# Env:
#   COVERAGE_SUMMARY  if set, also write the report table to this file
#                     (CI appends it to the job summary).
#   COVERAGE_HTML     if set, write an HTML report to this directory.
set -euo pipefail

here="$(cd "$(dirname "$0")" && pwd)"
repo="$(cd "$here/.." && pwd)"
build="${1:-$here/build/coverage}"
# ctest runs each test from inside the build dir, so the profile paths must be absolute
mkdir -p "$build"
build="$(cd "$build" && pwd)"

# Find clang and the matching llvm tools: xcrun on macOS, versioned names
# (llvm-profdata-18 ...) or plain names on Linux.
if command -v xcrun >/dev/null 2>&1 && xcrun --find llvm-profdata >/dev/null 2>&1; then
    cc="$(xcrun --find clang)"
    cxx="$(xcrun --find clang++)"
    profdata=(xcrun llvm-profdata)
    llvmcov=(xcrun llvm-cov)
else
    cc="${CC:-clang}"
    cxx="${CXX:-clang++}"
    ver="$("$cc" -dumpversion | cut -d. -f1)"
    pick() {
        if command -v "$1-$ver" >/dev/null 2>&1; then echo "$1-$ver"; else echo "$1"; fi
    }
    profdata=("$(pick llvm-profdata)")
    llvmcov=("$(pick llvm-cov)")
fi

flags="-fprofile-instr-generate -fcoverage-mapping"
cmake -S "$here" -B "$build" \
    -DCMAKE_BUILD_TYPE=Debug \
    -DCMAKE_C_COMPILER="$cc" -DCMAKE_CXX_COMPILER="$cxx" \
    -DCMAKE_C_FLAGS="$flags" -DCMAKE_CXX_FLAGS="$flags" \
    -DCMAKE_EXE_LINKER_FLAGS="$flags" >/dev/null
cmake --build "$build" -j8 >/dev/null

rm -rf "$build/profiles"
mkdir -p "$build/profiles"
LLVM_PROFILE_FILE="$build/profiles/%p-%m.profraw" ctest --test-dir "$build" --output-on-failure -j8

"${profdata[@]}" merge -sparse "$build"/profiles/*.profraw -o "$build/coverage.profdata"

# Every test executable in the build dir (gtest's own binaries live under _deps).
bins=()
while IFS= read -r b; do bins+=("$b"); done < <(
    find "$build" -maxdepth 1 -type f -name '*_test' -perm -u+x | sort
)
objs=("${bins[0]}")
for b in "${bins[@]:1}"; do objs+=(-object "$b"); done

# Firmware sources only: drop the tests, stubs and googletest.
ignore='(host_tests/|_deps/|googletest|/usr/)'
report=$("${llvmcov[@]}" report "${objs[@]}" -instr-profile="$build/coverage.profdata" \
    -ignore-filename-regex="$ignore" | sed "s#$repo/##")
echo "$report"

if [ -n "${COVERAGE_SUMMARY:-}" ]; then
    {
        echo '### Firmware host-test coverage'
        echo
        echo '```'
        echo "$report"
        echo '```'
    } >"$COVERAGE_SUMMARY"
fi

if [ -n "${COVERAGE_HTML:-}" ]; then
    "${llvmcov[@]}" show "${objs[@]}" -instr-profile="$build/coverage.profdata" \
        -ignore-filename-regex="$ignore" -format=html -output-dir="$COVERAGE_HTML"
    echo "HTML report: $COVERAGE_HTML/index.html"
fi
