#!/usr/bin/env bash
set -euo pipefail
here=$(cd "$(dirname "$0")/.." && pwd)
root=$(realpath "${1:?librime prefix}")
ort=$(realpath "${2:?ORT library directory}")
plugin=$(realpath "${3:?librime-echo.so}")
assets=$(realpath "${4:?echo asset folder}")
preset=''
if [[ -n ${5:-} ]]; then preset=$(realpath "$5"); fi
tmp=$(realpath "$(mktemp -d)")
trap 'rm -rf -- "$tmp"' EXIT
export TMPDIR="$tmp"
export LD_LIBRARY_PATH="$root/lib:$ort${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
g++ -std=c++17 -O1 -Wall -Wextra -I"$root/include" "$here/tests/rime_test.cc" -L"$root/lib" -lrime -ldl -o "$tmp/check"
cd "$tmp"
mkdir -p shared/echo normal custom broken/echo learn
cp "$assets"/{lex.bin,vectors.bin,encoder.onnx} shared/echo/
cp "$here/echo_flypy.schema.yaml" shared/
if [[ -n $preset ]]; then
  cp -L "$preset"/{default,punctuation,key_bindings}.yaml shared/
else
  cat >shared/default.yaml <<'YAML'
config_version: "1.0"
schema_list:
  - schema: echo_flypy
ascii_composer:
  switch_key: { Shift_L: inline_ascii, Shift_R: commit_text }
punctuator:
  half_shape:
    ",": { commit: "，" }
    "/": [ "、", "/", "／", "÷" ]
    '\': [ '、', '\', '＼' ]
YAML
fi
printf 'oops' >broken/echo/lex.bin
for profile in normal custom broken learn; do
  printf 'patch:\n  schema_list:\n    - schema: echo_flypy\n' >"$profile/default.custom.yaml"
  printf 'patch:\n  echo/enable_user_dict: false\n' >"$profile/echo_flypy.custom.yaml"
done
printf '  echo/max_candidates: 2\n  echo/max_length: 2\n  echo/correction: false\n  echo/initial_candidates: false\n' >>custom/echo_flypy.custom.yaml

# Exercise schema defaults without a custom schema patch, then opt in to learning
# in a separate profile. Quoted here-docs preserve tabs and literal backslashes.
mkdir -p extras/echo_extra
cp normal/default.custom.yaml extras/
# Compare Echo's slash menu with unfiltered native punctuation from the same preset.
printf '    - schema: punct_control\n' >>normal/default.custom.yaml
cat >shared/punct_control.schema.yaml <<'YAML'
schema:
  schema_id: punct_control
  name: Punctuation control
  version: "1.0"
engine:
  processors: [punctuator, express_editor]
  segmentors: [punct_segmentor, fallback_segmentor]
  translators: [punct_translator]
punctuator:
  import_preset: default
YAML
cat >extras/echo_extra/emoji.txt <<'EMOJI'
你好	👋|👋🏻
公民	👤
她有权利	💡
EMOJI
cat >extras/echo_extra/shortcuts.txt <<'SHORTCUTS'
样例 low	\qa	5
样例 Z	\qa	20
样例 A	\qa	20
样例 B	\qb	10
样例 home	\home	30
样例 red	\red	19
样例 blue	\blue	19
样例 green	\green	18
样例 gold	\gold	17
样例 pink	\pink	16
样例 gray	\gray	15
样例 white	\white	14
样例 black	\black	13
样例 invalid	qa	100
SHORTCUTS
cp -R extras extras-learn
printf 'patch:\n  echo/enable_user_dict: true\n' >extras-learn/echo_flypy.custom.yaml
for mode in normal custom broken extras; do
  "$tmp/check" "$plugin" "$tmp/shared" "$tmp/$mode" "$mode"
  if compgen -G "$mode/*.userdb" >/dev/null; then
    echo "FAIL: $mode created a disabled user dictionary" >&2
    exit 1
  fi
done

"$tmp/check" "$plugin" "$tmp/shared" "$tmp/extras-learn" extras-learn

# Separate processes, same disposable profile. Rime caches YAML timestamps in seconds.
learning() {
  local mode=$1 enabled=${2:-true} correction=${3:-true} selection=${4:-true}
  rm -f learn/build/echo_flypy.schema.yaml
  cat >learn/echo_flypy.custom.yaml <<YAML
patch:
  echo/enable_user_dict: $enabled
  echo/user_dict: ${5:-echo_probe}
  echo/correction: ${6:-true}
  echo/learn_correction: $correction
  echo/learn_selection: $selection
  echo/learn_auto_commit: false
YAML
  "$tmp/check" "$plugin" "$tmp/shared" "$tmp/learn" "$mode"
}
learning seed
learning recall
cp -a learn/echo_probe.userdb snapshot
learning disabled false
diff -r snapshot learn/echo_probe.userdb
learning no-correction true false true
learning no-selection true true false
learning forget
learning forgotten
learning implicit true true true echo_probe false

# Attempt to point at a real, populated DB under a different profile name,
# via shared fallback, and via a symlink. No menu effects, opens or writes.
cp -a snapshot learn/echo_other.userdb
cp -a snapshot shared/echo_shared.userdb
ln -s "$tmp/learn/echo_other.userdb" learn/echo_link.userdb
for name in echo_other echo_link echo_shared luna_pinyin ../echo_bad; do
  learning protected true true true "$name"
done
diff -r snapshot learn/echo_other.userdb
diff -r snapshot shared/echo_shared.userdb
test ! -e learn/echo_shared.userdb && test ! -e learn/luna_pinyin.userdb && test ! -e echo_bad.userdb
