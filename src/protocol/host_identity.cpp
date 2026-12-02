#include "host_identity.hpp"

#include <stdexcept>

namespace neko::detail {
namespace {

constexpr std::uint32_t note_gnu_build_id = 3;
constexpr std::uint32_t program_note = 4;

std::uint64_t read_le(std::span<const std::uint8_t> bytes, std::size_t offset, std::size_t size) {
  std::uint64_t value = 0;
  for (std::size_t i = 0; i < size; ++i) {
    value |= static_cast<std::uint64_t>(bytes[offset + i]) << (8 * i);
  }
  return value;
}

std::size_t align_up(std::size_t value, std::size_t alignment) {
  return (value + alignment - 1) / alignment * alignment;
}

} // namespace

std::string format_host_identity(std::span<const std::uint8_t> build_id) {
  constexpr char digits[] = "0123456789abcdef";
  std::string text{host_identity_prefix};
  for (const auto byte : build_id) {
    text += digits[byte >> 4];
    text += digits[byte & 0xf];
  }
  return text;
}

std::span<const std::uint8_t> find_gnu_build_id(std::span<const std::uint8_t> notes,
                                                std::size_t alignment) noexcept {
  if (alignment != 8) {
    alignment = 4;
  }
  std::size_t offset = 0;
  while (offset + 12 <= notes.size()) {
    const auto name_size = static_cast<std::size_t>(read_le(notes, offset, 4));
    const auto descriptor_size = static_cast<std::size_t>(read_le(notes, offset + 4, 4));
    const auto type = static_cast<std::uint32_t>(read_le(notes, offset + 8, 4));
    const std::size_t name_offset = offset + 12;
    if (name_size > notes.size() - name_offset) {
      return {};
    }
    const std::size_t descriptor_offset = align_up(name_offset + name_size, alignment);
    if (descriptor_offset > notes.size() || descriptor_size > notes.size() - descriptor_offset) {
      return {};
    }
    const std::string_view name{reinterpret_cast<const char*>(notes.data() + name_offset),
                                name_size};
    if (type == note_gnu_build_id && name == std::string_view{"GNU\0", 4} && descriptor_size != 0) {
      return notes.subspan(descriptor_offset, descriptor_size);
    }
    offset = align_up(descriptor_offset + descriptor_size, alignment);
  }
  return {};
}

std::span<const std::uint8_t> read_elf_build_id(std::span<const std::uint8_t> image) {
  constexpr std::size_t header_size = 64;
  constexpr std::size_t program_header_size = 56;
  if (image.size() < header_size || image[0] != 0x7f || image[1] != 'E' || image[2] != 'L' ||
      image[3] != 'F') {
    throw std::runtime_error("host library is not an ELF file");
  }
  if (image[4] != 2 || image[5] != 1) {
    throw std::runtime_error("host library is not a little-endian ELF64 file");
  }
  const auto program_offset = read_le(image, 32, 8);
  const auto entry_size = read_le(image, 54, 2);
  const auto entry_count = read_le(image, 56, 2);
  if (entry_size != program_header_size || program_offset > image.size() ||
      entry_count > (image.size() - program_offset) / program_header_size) {
    throw std::runtime_error("host library has a malformed program header table");
  }
  for (std::size_t i = 0; i < entry_count; ++i) {
    const std::size_t at = static_cast<std::size_t>(program_offset) + i * program_header_size;
    if (read_le(image, at, 4) != program_note) {
      continue;
    }
    const auto offset = read_le(image, at + 8, 8);
    const auto size = read_le(image, at + 32, 8);
    const auto alignment = read_le(image, at + 48, 8);
    if (offset > image.size() || size > image.size() - offset) {
      throw std::runtime_error("host library has a truncated note segment");
    }
    const auto found = find_gnu_build_id(
        image.subspan(static_cast<std::size_t>(offset), static_cast<std::size_t>(size)),
        static_cast<std::size_t>(alignment));
    if (!found.empty()) {
      return found;
    }
  }
  throw std::runtime_error("host library has no GNU build ID; link it with --build-id");
}

} // namespace neko::detail
