#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace neko::detail {

/// An interpose generation is built against one exact host library. Its
/// offer's `abi_id` is this prefix followed by the host's GNU build ID in
/// lowercase hexadecimal; the consumer derives the same text from the loaded
/// host and rejects any other.
inline constexpr std::string_view host_identity_prefix = "build-id:";

[[nodiscard]] std::string format_host_identity(std::span<const std::uint8_t> build_id);

/// Finds the `NT_GNU_BUILD_ID` descriptor in one ELF note segment. `alignment`
/// is the segment's note alignment (4 or 8). Returns an empty span when the
/// segment has no such note or is truncated.
[[nodiscard]] std::span<const std::uint8_t> find_gnu_build_id(std::span<const std::uint8_t> notes,
                                                              std::size_t alignment) noexcept;

/// Reads the GNU build ID of a little-endian ELF64 file image from its
/// `PT_NOTE` segments. Throws `std::runtime_error` when the image is not
/// such a file or carries no build ID.
[[nodiscard]] std::span<const std::uint8_t> read_elf_build_id(std::span<const std::uint8_t> image);

} // namespace neko::detail
