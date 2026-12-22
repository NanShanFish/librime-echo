#!/usr/bin/env bash
# Stage the native plugin and Echo-only preedit formatting in a fresh BiBi checkout.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
root=$(realpath "${1:?fresh BiBi checkout}")
apk=$(realpath "${2:?BiBi 3.3.12-v3 arm64 APK}")
assets=$(realpath "${3:?model bundle}")
ndk=$(realpath "${4:?NDK r27d}")
rime=$(realpath "${5:?matching librime sources}")
boost=$(realpath "${6:?Boost headers root}")
ort=$(realpath "${7:?ORT Android 1.22.0 AAR}")
app=$root/app
shared=$app/src/main/assets/shared
debug=$app/src/debug
abi=$app/prebuilt/arm64-v8a
test "$(git -C "$root" rev-parse HEAD)" = 378cd8d85fd855f2585701840f4ac3e84dff80a4
test -z "$(git -C "$root" status --porcelain)" || { echo 'Refusing dirty checkout' >&2; exit 1; }
for dest in "$shared/echo" "$shared/echo_flypy.schema.yaml" "$debug" "$app/prebuilt"; do
  if [[ -e "$dest" || -L "$dest" ]]; then echo "Refusing to overwrite $dest" >&2; exit 1; fi
done
(cd "$assets" && sha256sum --check "$here/../assets.sha256")
git -C "$root" apply --check "$here/bibi.patch"
python3 -BS "$here/bibi/prebuilt.py" "$root" "$apk"
bash "$here/build.sh" "$ndk" "$rime" "$boost" "$ort" "$abi/librime_jni.so" "$abi"
git -C "$root" apply "$here/bibi.patch"
mkdir -p "$debug/java/com/osfans/trime/echo" "$shared/echo"
cp "$here/BiBiCheck.kt" "$debug/java/com/osfans/trime/echo/"
cp "$here/bibi/debug/AndroidManifest.xml" "$debug/"
cp "$here/../echo_flypy.schema.yaml" "$shared/"
cp "$assets"/{encoder.onnx,lex.bin,vectors.bin} "$shared/echo/"
git -C "$root" diff --check
echo 'Staged. Review changes; use a bounded, single-worker :app:assembleDebug -x installOpenCCData.'
