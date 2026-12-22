#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
g++ -std=c++17 -Wall -Wextra -Werror -O1 -Isrc src/lexicon.cc tests/lexicon_test.cc -o "$tmp/lexicon_test"
"$tmp/lexicon_test" "$tmp"
