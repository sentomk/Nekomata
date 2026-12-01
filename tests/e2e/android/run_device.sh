#!/usr/bin/env bash
# Run against the device selected by ANDROID_SERIAL or the single attached device.
set -euo pipefail
build="${1:?usage: run_device.sh <build-directory>}"
remote=$(adb shell mktemp -d /data/local/tmp/nekomata.XXXXXXXX | tr -d '\r')
[[ "$remote" =~ ^/data/local/tmp/nekomata\.[a-zA-Z0-9]+$ ]]
trap 'adb shell rm -rf "$remote"' EXIT
adb push "$build/session/android_session" "$build/session/libandroid_test_host.so" "$build/session/"libgen_*.so "$remote/"
stage=$(mktemp -d)
trap 'rm -rf "$stage"; adb shell rm -rf "$remote"' EXIT
for seq in 1 2 3 4 5; do
  step=$seq
  if [[ $seq -ge 4 ]]; then step=1; fi
  module="libgen_$step.so"
  digest=$(cmake -E sha256sum "$build/session/$module" | cut -d' ' -f1)
  if [[ $seq == 4 ]]; then digest=$(printf '%064d' 0); fi
  cat > "$stage/offer$seq" <<MANIFEST
nekomata-android/1
group_id "counter"
sequence $seq
generation_id "$seq"
abi_id "counter-v1"
artifact "$module" "$digest"
entry "advance"
MANIFEST
done
adb push "$stage/"offer* "$remote/"
adb shell "LD_LIBRARY_PATH=$remote" "$remote/android_session" "$remote"
