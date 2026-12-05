#!/usr/bin/env bash
# Cross-build the installed package and link the same consumer used on hosts.
set -euo pipefail

ndk="${1:?usage: build_consumer.sh <android-ndk> <build-directory>}"
build="${2:?usage: build_consumer.sh <android-ndk> <build-directory>}"
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
mkdir -p "$build"
build=$(cd "$build" && pwd)
android_args=(
  -G Ninja
  "-DCMAKE_TOOLCHAIN_FILE=$ndk/build/cmake/android.toolchain.cmake"
  -DANDROID_ABI=arm64-v8a
  -DANDROID_PLATFORM=android-26
  -DANDROID_STL=c++_static
  -DCMAKE_BUILD_TYPE=Debug
)
cmake -S "$root" -B "$build/library" "${android_args[@]}" \
  -DNEKOMATA_BUILD_TESTS=OFF -DNEKOMATA_BUILD_EXAMPLES=OFF -DNEKOMATA_BUILD_TOOLS=OFF
cmake --build "$build/library"
cmake --install "$build/library" --prefix "$build/package"
cmake -S "$root/tests/tooling/install/consumer" -B "$build/consumer" "${android_args[@]}" \
  "-Dnekomata_DIR=$build/package/lib/cmake/nekomata"
cmake --build "$build/consumer"
cmake -S "$root" -B "$build/host-tools" -G Ninja -DNEKOMATA_BUILD_TESTS=OFF \
  -DNEKOMATA_BUILD_EXAMPLES=OFF -DNEKOMATA_ENABLE_DWARF_INSPECTION=OFF
cmake --build "$build/host-tools" --target neko_publisher
stream="$build/session/counter"
previous_sequence=0
for generation in 1 2 3 4 5; do
  step=$generation
  abi=counter-v1
  if [[ $generation == 3 ]]; then abi=incompatible; fi
  if [[ $generation == 5 ]]; then step=1; fi
  cmake -S "$root/tests/e2e/android/session" -B "$build/session" "${android_args[@]}" \
    -DCMAKE_BUILD_TYPE=RelWithDebInfo "-Dnekomata_DIR=$build/package/lib/cmake/nekomata" \
    "-DNEKOMATA_PUBLISHER_EXECUTABLE=$build/host-tools/tools/neko_publisher/neko_publisher" \
    "-DSTEP=$step" "-DCOUNTER_ABI=$abi" "-DOFFER_ROOT=$stream"
  if [[ $generation == 1 ]]; then cmake --build "$build/session" --target android_session; fi
  cmake --build "$build/session" --target counter_reload
  sequence=$(awk '$1 == "sequence" {print $2}' "$stream/latest")
  (( sequence > previous_sequence ))
  previous_sequence=$sequence
  artifact=$(awk '$1 == "artifact" {gsub(/"/, ""); print $2}' "$stream/latest")
  digest=$(cmake -E sha256sum "$stream/$artifact" | cut -d' ' -f1)
  grep -Fqx "artifact \"$artifact\" \"$digest\"" "$stream/latest"
  grep -Fqx 'nekomata-android/1' "$stream/latest"
  case $generation in
    3) sed 's/^abi_id "incompatible"/abi_id "counter-v1"/' "$stream/latest" ;;
    4) sed "s/$digest/$(printf '%064d' 0)/" "$stream/latest" ;;
    *) cat "$stream/latest" ;;
  esac > "$build/session/offer$generation"
done
# A no-op rebuild must leave the published offer untouched.
cmake --build "$build/session" --target counter_reload
cmp "$stream/latest" "$build/session/offer5"

# Interpose generations redirect the host's own entries. The host is built
# once; each later generation only builds hot_reload, which must leave the
# host and its build ID untouched.
stream="$build/interpose/hot"
for generation in 0 1 2; do
  cmake -S "$root/tests/e2e/android/interpose" -B "$build/interpose" "${android_args[@]}" \
    "-Dnekomata_DIR=$build/package/lib/cmake/nekomata" \
    "-DNEKOMATA_PUBLISHER_EXECUTABLE=$build/host-tools/tools/neko_publisher/neko_publisher" \
    "-DGENERATION=$generation" "-DOFFER_ROOT=$stream"
  if [[ $generation == 0 ]]; then
    cmake --build "$build/interpose" --target android_interpose
    host_digest=$(cmake -E sha256sum "$build/interpose/libinterpose_host.so")
    continue
  fi
  if [[ $generation == 1 ]]; then
    before=$(if [[ -f "$stream/latest" ]]; then cmake -E sha256sum "$stream/latest"; fi)
    cmake --build "$build/interpose" --target hot_preview > "$build/interpose/preview.txt"
    grep -Fxq 'Matched symbols: 9' "$build/interpose/preview.txt"
    grep -Fq '_ZN3hot6squareC1Ei' "$build/interpose/preview.txt"
    after=$(if [[ -f "$stream/latest" ]]; then cmake -E sha256sum "$stream/latest"; fi)
    [[ "$after" == "$before" ]]
  fi
  cmake --build "$build/interpose" --target hot_reload
  [[ $(cmake -E sha256sum "$build/interpose/libinterpose_host.so") == "$host_digest" ]]
  grep -Fqx 'nekomata-android-interpose/1' "$stream/latest"
  ! grep -q '^entry ' "$stream/latest"
  cp "$stream/latest" "$build/interpose/offer$generation"
done
# Rejections reuse generation 1's artifact under later sequences: offer 3
# names another host build, offer 4 a corrupt digest.
digest=$(awk '$1 == "artifact" {gsub(/"/, ""); print $3}' "$build/interpose/offer1")
last=$(awk '$1 == "sequence" {print $2}' "$build/interpose/offer2")
sed -e "s/^sequence .*/sequence $((last + 1))/" -e 's/^generation_id .*/generation_id "g-other-host"/' \
  -e 's/^abi_id "build-id:[0-9a-f]*"/abi_id "build-id:00"/' "$build/interpose/offer1" \
  > "$build/interpose/offer3"
sed -e "s/^sequence .*/sequence $((last + 2))/" -e 's/^generation_id .*/generation_id "g-corrupt"/' \
  -e "s/$digest/$(printf '%064d' 0)/" "$build/interpose/offer1" > "$build/interpose/offer4"
# Retry generation 1 twice against generation 2, first with an injected write
# failure in the test executable, then without it.
for offer in 5 6; do
  sed -e "s/^sequence .*/sequence $((last + offer - 2))/" \
    -e "s/^generation_id .*/generation_id \"g-retry-$offer\"/" "$build/interpose/offer1" \
    > "$build/interpose/offer$offer"
done
