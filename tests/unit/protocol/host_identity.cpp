#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include "protocol/host_identity.hpp"

#include <cstdint>
#include <stdexcept>
#include <vector>

namespace {

void put(std::vector<std::uint8_t>& bytes, std::size_t offset, std::uint64_t value,
         std::size_t size) {
  for (std::size_t i = 0; i < size; ++i) {
    bytes[offset + i] = static_cast<std::uint8_t>(value >> (8 * i));
  }
}

// One note: a 4-byte name padded to `alignment`, then the descriptor.
std::vector<std::uint8_t> note(std::uint32_t type, std::string_view name,
                               std::vector<std::uint8_t> descriptor, std::size_t alignment = 4) {
  const auto padded = [&](std::size_t size) {
    return (size + alignment - 1) / alignment * alignment;
  };
  std::vector<std::uint8_t> bytes(padded(12 + name.size()) + padded(descriptor.size()));
  put(bytes, 0, name.size(), 4);
  put(bytes, 4, descriptor.size(), 4);
  put(bytes, 8, type, 4);
  std::copy(name.begin(), name.end(), bytes.begin() + 12);
  std::copy(descriptor.begin(), descriptor.end(),
            bytes.begin() + static_cast<std::ptrdiff_t>(padded(12 + name.size())));
  return bytes;
}

// A minimal little-endian ELF64 image with one PT_NOTE segment.
std::vector<std::uint8_t> elf_with_notes(const std::vector<std::uint8_t>& notes,
                                         std::size_t alignment = 4) {
  std::vector<std::uint8_t> image(64 + 56);
  image[0] = 0x7f;
  image[1] = 'E';
  image[2] = 'L';
  image[3] = 'F';
  image[4] = 2;
  image[5] = 1;
  put(image, 32, 64, 8); // e_phoff
  put(image, 54, 56, 2); // e_phentsize
  put(image, 56, 1, 2);  // e_phnum
  put(image, 64, 4, 4);  // PT_NOTE
  put(image, 64 + 8, image.size(), 8);
  put(image, 64 + 32, notes.size(), 8);
  put(image, 64 + 48, alignment, 8);
  image.insert(image.end(), notes.begin(), notes.end());
  return image;
}

const std::string_view gnu{"GNU\0", 4};

} // namespace

TEST_CASE("the host identity is the build ID in lowercase hex") {
  const std::vector<std::uint8_t> id{0x01, 0xab, 0xff};
  CHECK(neko::detail::format_host_identity(id) == "build-id:01abff");
}

TEST_CASE("the build ID is found after other notes in either alignment") {
  for (const std::size_t alignment : {std::size_t{4}, std::size_t{8}}) {
    auto notes = note(1, gnu, {0, 0, 0, 0, 1, 2, 3, 4}, alignment);
    const auto id = note(3, gnu, {0xde, 0xad, 0xbe, 0xef, 0x01}, alignment);
    notes.insert(notes.end(), id.begin(), id.end());
    const auto image = elf_with_notes(notes, alignment);
    const auto found = neko::detail::read_elf_build_id(image);
    CHECK(neko::detail::format_host_identity(found) == "build-id:deadbeef01");
  }
}

TEST_CASE("images without a build ID or not in ELF64 form are rejected") {
  const auto other_owner = elf_with_notes(note(3, "XYZ", {1, 2, 3}));
  CHECK_THROWS_WITH_AS(static_cast<void>(neko::detail::read_elf_build_id(other_owner)),
                       "host library has no GNU build ID; link it with --build-id",
                       std::runtime_error);

  auto not_elf = elf_with_notes(note(3, gnu, {1}));
  not_elf[1] = 'X';
  CHECK_THROWS_WITH_AS(static_cast<void>(neko::detail::read_elf_build_id(not_elf)),
                       "host library is not an ELF file", std::runtime_error);

  auto elf32 = elf_with_notes(note(3, gnu, {1}));
  elf32[4] = 1;
  CHECK_THROWS_WITH_AS(static_cast<void>(neko::detail::read_elf_build_id(elf32)),
                       "host library is not a little-endian ELF64 file", std::runtime_error);

  auto truncated = elf_with_notes(note(3, gnu, {1}));
  put(truncated, 64 + 32, 4096, 8);
  CHECK_THROWS_WITH_AS(static_cast<void>(neko::detail::read_elf_build_id(truncated)),
                       "host library has a truncated note segment", std::runtime_error);
}

TEST_CASE("a truncated note never reads past its segment") {
  auto notes = note(3, gnu, {1, 2, 3, 4});
  notes.resize(notes.size() - 2);
  CHECK(neko::detail::find_gnu_build_id(notes, 4).empty());
}
