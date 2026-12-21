#!/usr/bin/env sh
set -eu
cd "$(dirname "$0")"
mkdir -p build
CXX=${CXX:-g++}
compile() {
    "$CXX" -std=c++17 -O2 -Wall -Wextra -Wpedantic -DNDEBUG "$@"
}
compile server/server.cpp -o build/server
compile client/client.cpp reliability/*.cpp -o build/client
if [ "${1:-}" = "--tests" ]; then
    for name in protocol_test telemetry_test test_reliable_channel; do
        compile "tests/$name.cpp" reliability/*.cpp -o "build/$name"
        "build/$name"
    done
    python3 tests/integration.py
    python3 tests/latency_integration.py
    python3 tests/reliability_integration.py
    python3 tools/check_samples.py
    python3 tools/check_reliability.py
fi
