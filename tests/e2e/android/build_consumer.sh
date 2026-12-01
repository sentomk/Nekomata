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
cmake -S "$root/tests/e2e/android/session" -B "$build/session" "${android_args[@]}" \
  "-Dnekomata_DIR=$build/package/lib/cmake/nekomata"
cmake --build "$build/session"
