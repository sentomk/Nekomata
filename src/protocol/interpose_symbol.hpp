#pragma once

#include <cstdint>

namespace neko::detail {

// ELF STB_GLOBAL/STT_FUNC definitions are redirect candidates. Weak functions
// and data copies participate in other linkage rules, not entry matching.
constexpr bool is_interpose_candidate(std::uint8_t info, std::uint16_t section) noexcept {
  return info == 0x12 && section != 0;
}

} // namespace neko::detail
