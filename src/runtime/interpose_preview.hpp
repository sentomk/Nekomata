#pragma once

#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <string_view>

namespace neko::detail {

struct interpose_preview {
  std::map<std::string, std::uint64_t> matched;
  // All exported function names at a matched host address, including aliases
  // that the generation does not define under their own names.
  std::map<std::uint64_t, std::set<std::string>> host_entries;

  [[nodiscard]] std::string describe() const;
  void require_exact(const std::set<std::string>& expected) const;
};

[[nodiscard]] interpose_preview preview_interpose(std::string_view host, std::string_view module);

} // namespace neko::detail
