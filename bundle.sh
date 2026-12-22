#!/usr/bin/env bash
# Data only: this archive requires a host with the Echo components registered.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
assets=$(realpath "${1:?directory with the three R2 files}")
target=$(realpath -m "${2:?output .zip}")
[[ $target == *.zip && ! -e $target && ! -L $target ]] || exit 2
(cd "$assets" && sha256sum -c "$here/assets.sha256")
mkdir -p "$(dirname "$target")"
tmp=$(mktemp -d "$(dirname "$target")/.bundle-XXXXXXXX")
trap 'rm -rf -- "$tmp"' EXIT
cd "$tmp"
mkdir echo
cp "$here"/{echo_flypy.schema.yaml,assets.sha256,MODEL.md,NOTICE.md,LICENSE} .
mkdir LICENSES
cp "$here"/LICENSES/{Apache-2.0,CC-BY-4.0}.txt LICENSES/
cp "$assets"/{encoder.onnx,lex.bin,vectors.bin} echo/
(cd echo && sha256sum -c "$here/assets.sha256")
zip -q -X -1 data.zip echo_flypy.schema.yaml echo/{encoder.onnx,lex.bin,vectors.bin} \
  assets.sha256 MODEL.md NOTICE.md LICENSE LICENSES/{Apache-2.0,CC-BY-4.0}.txt
ln data.zip "$target"
