#pragma once

#include "entry_patch.hpp"

#include <backends/wasm/candidate.hpp>

#include <algorithm>
#include <array>
#include <cstring>
#include <vector>

namespace neko::android {

// Split entries at page boundaries during preparation. Each protection change
// then affects exactly one RX text page, even when an entry spans two mappings.
class entry_transaction {
public:
  explicit entry_transaction(std::size_t page_size) : page_size_(page_size) {}

  void add(std::uintptr_t entry, const std::array<std::uint32_t, entry_patch_words>& code) {
    std::span<const std::byte> bytes = std::as_bytes(std::span{code});
    while (!bytes.empty()) {
      const auto offset = entry % page_size_;
      const auto length = std::min(bytes.size(), page_size_ - offset);
      auto& part = parts_.emplace_back();
      part.address = reinterpret_cast<std::byte*>(entry);
      part.page = reinterpret_cast<void*>(entry - offset);
      part.length = length;
      std::memcpy(part.code.data(), bytes.data(), length);
      bytes = bytes.subspan(length);
      entry += length;
    }
    ++entries_;
  }

  [[nodiscard]] std::size_t entry_count() const noexcept { return entries_; }

  // Capture immediately before each write: aliases may update the same bytes
  // twice, and a later generation must restore its predecessor, not baseline.
  template <typename Pages>
  wasm::redirect_commit commit(Pages& pages) noexcept {
    std::size_t dirty = 0;
    for (auto& part : parts_) {
      std::memcpy(part.before.data(), part.address, part.length);
      const auto outcome = write(pages, part, part.code);
      if (outcome != write_result::untouched) {
        ++dirty;
      }
      if (outcome != write_result::complete) {
        bool restored = true;
        while (dirty != 0) {
          const auto& prior = parts_[--dirty];
          if (write(pages, prior, prior.before) != write_result::complete) {
            restored = false;
          }
        }
        return restored ? wasm::redirect_commit::rolled_back
                        : wasm::redirect_commit::rollback_failed;
      }
    }
    return wasm::redirect_commit::committed;
  }

private:
  using entry_bytes = std::array<std::byte, entry_patch_words * sizeof(std::uint32_t)>;
  struct fragment {
    std::byte* address;
    void* page;
    std::size_t length;
    entry_bytes code;
    entry_bytes before;
  };
  enum class write_result { untouched, modified, complete };

  template <typename Pages>
  static write_result write(Pages& pages, const fragment& part, const entry_bytes& bytes) noexcept {
    if (!pages.make_writable(part.page)) {
      return write_result::untouched;
    }
    std::memcpy(part.address, bytes.data(), part.length);
    const bool executable = pages.restore_rx(part.page);
    pages.flush(part.address, part.length);
    return executable ? write_result::complete : write_result::modified;
  }

  std::size_t page_size_;
  std::size_t entries_ = 0;
  std::vector<fragment> parts_;
};

} // namespace neko::android
