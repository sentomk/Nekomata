#pragma once

#include <backends/wasm/candidate.hpp>

#include <elf.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <unordered_map>

namespace neko::android {

// The already-loaded host library whose entries interpose generations
// redirect. Lookups only resolve symbols defined by the host itself.
class interpose_host {
public:
  // Throws `std::runtime_error` when the library is not loaded or has no
  // GNU build ID.
  explicit interpose_host(const std::string& soname);
  ~interpose_host();
  interpose_host(const interpose_host&) = delete;
  interpose_host& operator=(const interpose_host&) = delete;

  // `build-id:<hex>`, the identity interpose offers must name.
  [[nodiscard]] const std::string& identity() const noexcept { return identity_; }
  // The host's own definition of `name`, or null.
  [[nodiscard]] void* find(const char* name) const noexcept;
  // The size of the exported function that starts at `entry`, or 0.
  [[nodiscard]] std::size_t function_size(const void* entry) const noexcept;

private:
  void index_function_sizes(const Elf64_Dyn* dynamic);

  void* handle_ = nullptr;
  std::uintptr_t base_ = 0;
  std::string identity_;
  std::unordered_map<std::uintptr_t, std::size_t> function_sizes_;
};

// Prepares one loaded generation for redirect activation: binds the data it
// shares with the host back to the host's objects, then plans one entry
// write per strong function the host also defines. `image` is the verified
// file the loader opened as `handle`. On failure returns null and sets
// `error`; the caller discards the generation.
[[nodiscard]] std::unique_ptr<wasm::entry_redirector>
prepare_interpose(const interpose_host& host, std::span<const std::uint8_t> image, void* handle,
                  std::string& error);

} // namespace neko::android
