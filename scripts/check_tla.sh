#!/bin/sh
# Model-checks specs/ with TLC, and checks host_tests/fixtures/ota_policy_table.txt
# is what specs/ota/OtaPolicy.tla answers. --write-table rewrites the table.
set -eu

TLA_VERSION=1.7.4
TLA_SHA256=936a262061c914694dfd669a543be24573c45d5aa0ff20a8b96b23d01e050e88
ROOT=$(cd "$(dirname "$0")/.." && pwd)
TOOLS="$ROOT/specs/.tools"
JAR="$TOOLS/tla2tools-$TLA_VERSION.jar"
TABLE="$ROOT/host_tests/fixtures/ota_policy_table.txt"

if [ ! -f "$JAR" ]; then
    mkdir -p "$TOOLS"
    curl -fsSL -o "$JAR.part" \
        "https://github.com/tlaplus/tlaplus/releases/download/v$TLA_VERSION/tla2tools.jar"
    echo "$TLA_SHA256  $JAR.part" | shasum -a 256 -c - >/dev/null
    mv "$JAR.part" "$JAR"
fi

tlc() {
    java -XX:+UseParallelGC -cp "$JAR" tlc2.TLC -workers auto -cleanup \
        -metadir "$TOOLS/states" "$@"
}

cd "$ROOT/specs/ota"
tlc -config OtaPolicyTable.cfg OtaPolicyTable.tla >"$TOOLS/table.log" 2>&1 || {
    cat "$TOOLS/table.log"
    exit 1
}
sed -n 's/^"\(.*\)"$/\1/p' "$TOOLS/table.log" | LC_ALL=C sort >"$TOOLS/table.txt"
if [ "${1:-}" = "--write-table" ]; then
    cp "$TOOLS/table.txt" "$TABLE"
    echo "Wrote $TABLE"
elif ! diff -u "$TABLE" "$TOOLS/table.txt"; then
    echo "$TABLE is out of date: run scripts/check_tla.sh --write-table" >&2
    exit 1
fi

# Each spec's scenarios: specs/<dir>/<Spec>_*.cfg
check() {
    cd "$ROOT/specs/$1"
    for cfg in "$2"_*.cfg; do
        printf '%s: ' "$cfg"
        if tlc -config "$cfg" "$2.tla" >"$TOOLS/run.log" 2>&1; then
            grep -o '[0-9]* distinct states found' "$TOOLS/run.log" | tail -1
        else
            echo FAILED
            cat "$TOOLS/run.log"
            exit 1
        fi
    done
}

check ota OtaUpdate
check ota OtaWake
check ota OtaChannel
check ota OtaRollback
check wifi WifiSetup
check wifi WifiLink
check display CurrentImage
check rotation RotationStore
