#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
g++ -std=c++17 -Wall -Wextra -Werror -O1 -Isrc tests/extras_test.cc -o "$tmp/extras_test"
"$tmp/extras_test" "$tmp"
