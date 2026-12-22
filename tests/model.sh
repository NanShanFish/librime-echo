#!/usr/bin/env bash
set -euo pipefail
if [[ $# != 3 ]]; then
  echo "usage: $0 ORT_INCLUDE_DIR ORT_LIB_DIR ECHO_ASSETS_DIR" >&2
  exit 2
fi
here=$(dirname -- "$0")
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
export TMPDIR="$tmp"
g++ -std=c++17 -Wall -Wextra -Werror -O1 -isystem "$1" -I"$here/../src" \
  "$here/model_test.cc" "$here/../src/model.cc" -L"$2" -lonnxruntime -o "$tmp/model_test"
LD_LIBRARY_PATH="$2${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}" "$tmp/model_test" "$3"
