#!/usr/bin/env bash
# Build against the exact BiBi engine, not a second copy of librime.
set -euo pipefail
here=$(cd "$(dirname "$0")/.." && pwd)
ndk=$(realpath "${1:?NDK r27d}")
rime=$(realpath "${2:?librime sources matching BiBi}")
boost=$(realpath "${3:?Boost headers root (contains boost/)}")
ort=$(realpath "${4:?ORT 1.22.0 Android AAR}")
jni=$(realpath "${5:?BiBi 3.3.12-v3 arm64 librime_jni.so}")
out=${6:?empty output directory}
mkdir -p "$out"
out=$(realpath "$out")
for lib in librime-echo.so librime-echo-host.so libonnxruntime.so; do
  test ! -e "$out/$lib" || exit 2
done
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
mkdir -p "$tmp/rime"
# Match BiBi: no glog; only the two optional logging switches affect the headers.
touch "$tmp/rime/build_config.h"
unzip -q "$ort" 'headers/*' 'jni/arm64-v8a/libonnxruntime.so' -d "$tmp"
tool=$ndk/toolchains/llvm/prebuilt/linux-x86_64/bin
"$tool/aarch64-linux-android28-clang++" -std=c++17 -O2 -fPIC -shared -static-libstdc++ \
  -Wl,-z,max-page-size=16384 -Wl,--no-undefined -Wl,-soname,librime-echo.so \
  -I"$tmp" -isystem "$tmp/headers" -isystem "$rime/src" -isystem "$rime/include" -isystem "$boost" \
  "$here/src/lexicon.cc" "$here/src/model.cc" "$here/src/plugin.cc" "$here/android/bootstrap.cc" \
  "$jni" "$tmp/jni/arm64-v8a/libonnxruntime.so" -o "$tmp/librime-echo.so"
# Keep the engine ahead of the plugin in the local group's symbol lookup order.
"$tool/aarch64-linux-android28-clang" -O2 -fPIC -shared -Wl,-z,max-page-size=16384 \
  -Wl,--no-undefined -Wl,-soname,librime-echo-host.so "$here/android/host.c" \
  -Wl,--no-as-needed "$jni" "$tmp/librime-echo.so" -o "$tmp/librime-echo-host.so"
"$tool/llvm-strip" --strip-unneeded "$tmp/"*.so
cp "$tmp/"*.so "$tmp/jni/arm64-v8a/libonnxruntime.so" "$out/"
