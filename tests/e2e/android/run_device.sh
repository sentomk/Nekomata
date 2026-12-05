#!/usr/bin/env bash
# Run against the device selected by ANDROID_SERIAL or the single attached device.
set -euo pipefail
build="${1:?usage: run_device.sh <build-directory>}"
remote=$(adb shell mktemp -d /data/local/tmp/nekomata.XXXXXXXX | tr -d '\r')
[[ "$remote" =~ ^/data/local/tmp/nekomata\.[a-zA-Z0-9]+$ ]]
trap 'adb shell rm -rf "$remote"' EXIT
adb push "$build/session/android_session" "$build/session/libandroid_test_host.so" \
  "$build/session/"offer{1,2,3,4,5} "$remote/"
adb shell mkdir "$remote/counter"
adb push "$build/session/counter/modules" "$remote/counter/"
adb shell "LD_LIBRARY_PATH=$remote" "$remote/android_session" "$remote"

adb push "$build/interpose/android_interpose" "$build/interpose/libinterpose_host.so" \
  "$build/interpose/"offer{1,2,3,4,5,6} "$remote/"
adb shell mkdir "$remote/hot"
adb push "$build/interpose/hot/modules" "$remote/hot/"
adb shell "LD_LIBRARY_PATH=$remote" "$remote/android_interpose" "$remote"
