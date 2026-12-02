#pragma once

#include <neko/wasm.hpp>

#include <filesystem>
#include <string>
#include <vector>

namespace neko::android {

/// One interpose reload group: a stream of generations published by
/// `neko_publisher android-interpose`.
struct interpose_group {
  std::string group_id;
  /// The group's `latest` manifest, relative to `interpose_options::root`.
  std::filesystem::path manifest_path;
};

/// Interpose reload redirects the host library's own functions: any strong
/// function a generation defines that the host also defines is replaced, and
/// the data both define is bound to the host's object. The host must be
/// loaded, exported with default visibility (inline functions included) and
/// linked with a GNU build ID. `-fpatchable-function-entry=4` reserves each
/// entry's 16-byte jump; without it, an entry is overwritten only when it is
/// at least 16 bytes long, makes no call in its first three instructions and
/// is never branched back into, and any other entry rejects the generation.
struct interpose_options {
  /// App-owned directory that holds every group's manifest.
  std::filesystem::path root;
  /// The host's soname, for example `liblynx.so`.
  std::string host_library;
  std::vector<interpose_group> groups;
};

#if defined(__ANDROID__) && defined(__aarch64__)
/// Observe local, immutable arm64 module generations registered by the build.
[[nodiscard]] backend_handle create_backend();
/// Resolve registered manifest paths under an app-owned directory.
[[nodiscard]] backend_handle create_backend(const std::filesystem::path& root);
/// Observe interpose generations for the given groups. Throws when the host
/// is not loaded or has no build ID, or when no group is given.
[[nodiscard]] backend_handle create_interpose_backend(interpose_options options);
#endif

/// A typed entry in a cooperative reload group. Call at host-controlled safe points.
template <typename Signature>
using plt_slot = wasm::plt_slot<Signature>;

} // namespace neko::android
