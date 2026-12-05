#include "interpose_preview.hpp"

#include <protocol/interpose_symbol.hpp>

#include <cstdlib>
#include <sstream>
#include <stdexcept>

#if defined(__GNUG__)
#include <cxxabi.h>
#endif

namespace neko::detail {
namespace {

// Read the on-disk layout, not the native host's ELF structs: the publisher
// also runs on systems without <elf.h> and sections need not be aligned.
std::string_view slice(std::string_view data, std::uint64_t offset, std::uint64_t size) {
  if (offset > data.size() || size > data.size() - offset) {
    throw std::runtime_error("truncated ELF table");
  }
  return data.substr(static_cast<std::size_t>(offset), static_cast<std::size_t>(size));
}

std::uint64_t number(std::string_view data, std::size_t offset, std::size_t width) {
  std::uint64_t result = 0;
  unsigned shift = 0;
  for (const char byte : slice(data, offset, width)) {
    result |= static_cast<std::uint64_t>(static_cast<unsigned char>(byte)) << shift;
    shift += 8;
  }
  return result;
}

struct symbol {
  std::string_view name;
  std::uint64_t address;
  std::uint8_t info;
  std::uint8_t visibility;
  std::uint16_t section;
  bool nondefault_version;
};

template <typename Visit>
void visit_symbols(std::string_view image, Visit visit) {
  if (image.size() < 64 ||
      image.substr(0, 6) != "\x7f"
                            "ELF\x02\x01" ||
      number(image, 16, 2) != 3 || number(image, 18, 2) != 183) {
    throw std::runtime_error("expected an AArch64 little-endian ELF64 shared library");
  }
  const auto count = number(image, 60, 2);
  if (number(image, 58, 2) != 64 || count == 0) {
    throw std::runtime_error("expected ELF64 section headers");
  }
  const auto sections = slice(image, number(image, 40, 8), count * 64);
  const auto section = [sections](std::uint64_t i) { return slice(sections, i * 64, 64); };
  const auto contents = [image](std::string_view header) {
    return slice(image, number(header, 24, 8), number(header, 32, 8));
  };
  std::uint64_t dynsym = 0;
  for (std::uint64_t i = 1; i < count; ++i) {
    if (number(section(i), 4, 4) == 11) { // SHT_DYNSYM
      if (dynsym != 0) {
        throw std::runtime_error("ambiguous dynamic symbol tables");
      }
      dynsym = i;
    }
  }
  if (dynsym == 0) {
    throw std::runtime_error("no dynamic symbol table");
  }
  const auto table = section(dynsym);
  const auto symbols = contents(table);
  const auto strings = section(number(table, 40, 4));
  if (number(table, 56, 8) != 24 || symbols.size() % 24 != 0 || number(strings, 4, 4) != 3) {
    throw std::runtime_error("invalid dynamic symbol table");
  }
  const auto names = contents(strings);
  std::string_view versions;
  for (std::uint64_t i = 1; i < count; ++i) {
    const auto header = section(i);
    if (number(header, 4, 4) == 0x6fffffff && number(header, 40, 4) == dynsym) { // SHT_GNU_versym
      versions = contents(header);
      if (versions.size() != symbols.size() / 24 * 2) {
        throw std::runtime_error("invalid dynamic symbol versions");
      }
    }
  }
  for (std::size_t i = 0; i < symbols.size() / 24; ++i) {
    const auto sym = symbols.substr(i * 24, 24);
    const auto offset = static_cast<std::size_t>(number(sym, 0, 4));
    const auto end = names.find('\0', offset);
    if (end == std::string_view::npos) {
      throw std::runtime_error("invalid dynamic symbol name");
    }
    visit(symbol{names.substr(offset, end - offset), number(sym, 8, 8),
                 static_cast<std::uint8_t>(sym[4]), static_cast<std::uint8_t>(sym[5] & 3),
                 static_cast<std::uint16_t>(number(sym, 6, 2)),
                 !versions.empty() && (number(versions, 2 * i, 2) & 0x8000) != 0});
  }
}

std::string display_name(const std::string& name) {
#if defined(__GNUG__)
  if (name.starts_with("_Z")) {
    int status = 0;
    char* demangled = abi::__cxa_demangle(name.c_str(), nullptr, nullptr, &status);
    if (demangled != nullptr) {
      std::string label = name + " (" + demangled + ")";
      std::free(demangled);
      return label;
    }
  }
#endif
  return name;
}

} // namespace

interpose_preview preview_interpose(std::string_view host, std::string_view module) {
  std::set<std::string_view> candidates;
  visit_symbols(module, [&](symbol sym) {
    if (!sym.name.empty() && is_interpose_candidate(sym.info, sym.section)) {
      candidates.insert(sym.name);
    }
  });
  interpose_preview plan;
  const auto exported = [](symbol sym) {
    const auto binding = sym.info >> 4;
    return sym.section != 0 && (binding == 1 || binding == 2) &&
           (sym.visibility == 0 || sym.visibility == 3) && !sym.name.empty();
  };
  visit_symbols(host, [&](symbol sym) {
    if (exported(sym) && candidates.contains(sym.name)) {
      // dlsym resolves a name, not a typed function declaration. Don't claim
      // an exact set for collisions that require dynamic linker evaluation.
      if ((sym.info & 15) != 2 || sym.nondefault_version || sym.section >= 0xff00 ||
          !plan.matched.emplace(sym.name, sym.address).second) {
        throw std::runtime_error("ambiguous or unsupported host definition: " +
                                 std::string(sym.name));
      }
      plan.host_entries.try_emplace(sym.address);
    }
  });
  visit_symbols(host, [&](symbol sym) {
    if (exported(sym) && (sym.info & 15) == 2 && !sym.nondefault_version) {
      if (auto entry = plan.host_entries.find(sym.address); entry != plan.host_entries.end()) {
        entry->second.emplace(sym.name);
      }
    }
  });
  return plan;
}

std::string interpose_preview::describe() const {
  std::ostringstream out;
  out << "Matched symbols: " << matched.size() << "\nDistinct host entries: " << host_entries.size()
      << '\n';
  for (const auto& [name, address] : matched) {
    out << "  " << display_name(name) << " @ 0x" << std::hex << address << '\n';
  }
  for (const auto& [address, aliases] : host_entries) {
    if (aliases.size() > 1) {
      out << "Aliases at 0x" << std::hex << address << ':';
      for (const auto& name : aliases) {
        out << ' ' << name;
      }
      out << '\n';
    }
  }
  return out.str();
}

void interpose_preview::require_exact(const std::set<std::string>& expected) const {
  std::ostringstream diff;
  for (const auto& name : expected) {
    if (!matched.contains(name)) {
      diff << "\nmissing: " << display_name(name);
    }
  }
  for (const auto& [name, address] : matched) {
    if (!expected.contains(name)) {
      diff << "\nunexpected: " << display_name(name);
    }
  }
  const auto difference = diff.str();
  if (!difference.empty()) {
    throw std::runtime_error("interpose redirect set mismatch (expected " +
                             std::to_string(expected.size()) + ", matched " +
                             std::to_string(matched.size()) + ")" + difference);
  }
}

} // namespace neko::detail
