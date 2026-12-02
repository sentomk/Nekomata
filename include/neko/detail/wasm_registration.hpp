#pragma once

// Internal build/runtime contract. Only generated registration TUs use this
// header; application code uses the public factory, never these records.
#include <cstddef>
#include <iterator>
#include <string_view>

namespace neko::wasm::detail {
struct group_record {
  template <typename Entries>
  constexpr group_record(std::string_view group, std::string_view manifest, std::string_view abi,
                         const Entries& names, group_record* following = nullptr)
      : group_id(group), manifest_url(manifest), abi_id(abi), entries(std::data(names)),
        entry_count(std::size(names)), next(following) {}

  std::string_view group_id;
  std::string_view manifest_url;
  std::string_view abi_id;
  const std::string_view* entries;
  std::size_t entry_count;
  group_record* next;
};

// Called during main-module startup with static-lifetime data; never allocates
// or throws. Factories validate and copy the completed registry after startup.
void register_group(group_record& record) noexcept;
} // namespace neko::wasm::detail
