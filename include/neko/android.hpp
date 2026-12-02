#pragma once

#include <neko/wasm.hpp>

namespace neko::android {
#if defined(__ANDROID__) && defined(__aarch64__)
/// Observe local, immutable arm64 module generations registered by the build.
[[nodiscard]] backend_handle create_backend();
/// Resolve registered manifest paths under an app-owned directory.
[[nodiscard]] backend_handle create_backend(const std::filesystem::path& root);
#endif

/// A typed entry in a cooperative reload group. Call at host-controlled safe points.
template <typename Signature>
using plt_slot = wasm::plt_slot<Signature>;

} // namespace neko::android
