#pragma once

// Decides whether an AArch64 host function can take the 16-byte redirect
// `ldr x16, #8; br x16; .quad target` at its entry. Portable so host tests
// can exercise it.

#include <cstddef>
#include <cstdint>
#include <span>

namespace neko::android {

inline constexpr std::uint32_t aarch64_nop = 0xd503201f;
inline constexpr std::uint32_t aarch64_ldr_x16_literal = 0x58000050; // ldr x16, #8
inline constexpr std::uint32_t aarch64_br_x16 = 0xd61f0200;          // br x16
inline constexpr std::size_t entry_patch_words = 4;

enum class entry_verdict {
  // Four NOPs from `-fpatchable-function-entry=4`.
  reserved,
  // An earlier generation's redirect.
  redirected,
  // Ordinary code that can be overwritten: nothing returns into or branches
  // into the replaced words, so no thread can run them once the caller has
  // quiesced every thread that could be inside the function's first words.
  overwritable,
  // Shorter than the redirect, or of unknown size.
  too_short,
  // A call in the first three words would return into the redirect.
  calls_in_entry,
  // A branch inside the function targets a replaced word other than the first.
  branch_into_entry,
};

namespace detail {

// The word offset a direct branch at `word` jumps by, or zero when `word`
// is not a direct branch.
constexpr std::int64_t branch_offset(std::uint32_t word) noexcept {
  const auto signed_field = [word](unsigned shift, unsigned bits) {
    const std::uint32_t field = (word >> shift) & ((1U << bits) - 1);
    const std::uint32_t sign = 1U << (bits - 1);
    return static_cast<std::int64_t>(field ^ sign) - static_cast<std::int64_t>(sign);
  };
  if ((word & 0x7c000000U) == 0x14000000U) { // B, BL
    return signed_field(0, 26);
  }
  if ((word & 0xff000000U) == 0x54000000U) { // B.cond, BC.cond
    return signed_field(5, 19);
  }
  if ((word & 0x7e000000U) == 0x34000000U) { // CBZ, CBNZ
    return signed_field(5, 19);
  }
  if ((word & 0x7e000000U) == 0x36000000U) { // TBZ, TBNZ
    return signed_field(5, 14);
  }
  return 0;
}

constexpr bool is_call(std::uint32_t word) noexcept {
  return (word & 0xfc000000U) == 0x94000000U || // BL
         (word & 0xfffffc1fU) == 0xd63f0000U || // BLR
         (word & 0xfefff800U) == 0xd63f0800U;   // BLRAA, BLRAAZ, BLRAB, BLRABZ
}

} // namespace detail

// `entry` holds at least the first four words of the function. `body` is the
// whole function when its size is known, or empty.
constexpr entry_verdict classify_entry(std::span<const std::uint32_t> entry,
                                       std::span<const std::uint32_t> body) noexcept {
  if (entry.size() >= entry_patch_words && entry[0] == aarch64_nop && entry[1] == aarch64_nop &&
      entry[2] == aarch64_nop && entry[3] == aarch64_nop) {
    return entry_verdict::reserved;
  }
  if (entry.size() >= 2 && entry[0] == aarch64_ldr_x16_literal && entry[1] == aarch64_br_x16) {
    return entry_verdict::redirected;
  }
  if (body.size() < entry_patch_words) {
    return entry_verdict::too_short;
  }
  for (std::size_t i = 0; i + 1 < entry_patch_words; ++i) {
    if (detail::is_call(body[i])) {
      return entry_verdict::calls_in_entry;
    }
  }
  for (std::size_t i = 0; i < body.size(); ++i) {
    const std::int64_t offset = detail::branch_offset(body[i]);
    if (offset == 0) {
      continue;
    }
    const std::int64_t target = static_cast<std::int64_t>(i) + offset;
    if (target > 0 && target < static_cast<std::int64_t>(entry_patch_words)) {
      return entry_verdict::branch_into_entry;
    }
  }
  return entry_verdict::overwritable;
}

} // namespace neko::android
