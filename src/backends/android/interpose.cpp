#include "interpose.hpp"

#include "entry_patch.hpp"

#include <protocol/host_identity.hpp>

#include <dlfcn.h>
#include <elf.h>
#include <link.h>
#include <sys/mman.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <stdexcept>
#include <utility>
#include <vector>

namespace neko::android {
namespace {

constexpr std::size_t entry_bytes = entry_patch_words * sizeof(std::uint32_t);

std::uintptr_t page_of(std::uintptr_t address) {
  return address & ~(static_cast<std::uintptr_t>(getpagesize()) - 1);
}

std::uintptr_t image_base(const void* address) {
  Dl_info info{};
  return address != nullptr && dladdr(address, &info) != 0
             ? reinterpret_cast<std::uintptr_t>(info.dli_fbase)
             : 0;
}

// Rewrites `entry_bytes` of code. RWX is tried first; where it is refused the
// page is briefly writable and not executable, which is safe only because the
// caller has quiesced every thread that could run reloadable code.
bool write_code(std::uintptr_t address, const std::uint32_t (&code)[4]) noexcept {
  const std::uintptr_t page = page_of(address);
  const std::size_t length = page_of(address + entry_bytes - 1) - page + getpagesize();
  auto* target = reinterpret_cast<void*>(page);
  if (mprotect(target, length, PROT_READ | PROT_WRITE | PROT_EXEC) != 0 &&
      mprotect(target, length, PROT_READ | PROT_WRITE) != 0) {
    return false;
  }
  std::memcpy(reinterpret_cast<void*>(address), code, entry_bytes);
  const bool restored = mprotect(target, length, PROT_READ | PROT_EXEC) == 0;
  __builtin___clear_cache(reinterpret_cast<char*>(address),
                          reinterpret_cast<char*>(address + entry_bytes));
  return restored;
}

class redirector final : public wasm::entry_redirector {
public:
  struct patch {
    std::uintptr_t entry;
    std::uint32_t code[4];
    std::uint32_t before[4];
  };

  redirector(std::vector<patch> patches, std::size_t new_functions, std::size_t rebound)
      : patches_(std::move(patches)), new_functions_(new_functions), rebound_(rebound) {}

  wasm::redirect_commit commit() noexcept override {
    std::size_t written = 0;
    for (; written < patches_.size(); ++written) {
      auto& next = patches_[written];
      std::memcpy(next.before, reinterpret_cast<const void*>(next.entry), entry_bytes);
      if (!write_code(next.entry, next.code)) {
        break;
      }
    }
    if (written == patches_.size()) {
      return wasm::redirect_commit::committed;
    }
    // Restore what this commit wrote, newest first, including the partially
    // written entry whose `before` bytes were captured.
    bool restored = true;
    for (std::size_t i = written + 1; i-- > 0;) {
      restored = write_code(patches_[i].entry, patches_[i].before) && restored;
    }
    return restored ? wasm::redirect_commit::rolled_back : wasm::redirect_commit::rollback_failed;
  }
  std::size_t redirected_count() const noexcept override { return patches_.size(); }
  std::size_t new_function_count() const noexcept override { return new_functions_; }
  std::size_t rebound_data_count() const noexcept override { return rebound_; }

private:
  std::vector<patch> patches_;
  std::size_t new_functions_;
  std::size_t rebound_;
};

// The dynamic symbol and relocation tables of the generation file.
struct dynamic_view {
  const Elf64_Ehdr* header = nullptr;
  const Elf64_Shdr* sections = nullptr;
  std::span<const Elf64_Sym> symbols;
  std::size_t symbol_section = 0;
  const char* names = nullptr;
  std::size_t names_size = 0;
  std::uint64_t relro_begin = 0;
  std::uint64_t relro_end = 0;

  bool parse(std::span<const std::uint8_t> image, std::string& error) {
    if (image.size() < sizeof(Elf64_Ehdr)) {
      error = "interpose generation is not an ELF64 file";
      return false;
    }
    header = reinterpret_cast<const Elf64_Ehdr*>(image.data());
    if (std::memcmp(header->e_ident, ELFMAG, SELFMAG) != 0 ||
        header->e_ident[EI_CLASS] != ELFCLASS64 || header->e_machine != EM_AARCH64) {
      error = "interpose generation is not an AArch64 ELF64 file";
      return false;
    }
    if (header->e_shentsize != sizeof(Elf64_Shdr) || header->e_shoff > image.size() ||
        header->e_shnum > (image.size() - header->e_shoff) / sizeof(Elf64_Shdr) ||
        header->e_phentsize != sizeof(Elf64_Phdr) || header->e_phoff > image.size() ||
        header->e_phnum > (image.size() - header->e_phoff) / sizeof(Elf64_Phdr)) {
      error = "interpose generation has malformed header tables";
      return false;
    }
    sections = reinterpret_cast<const Elf64_Shdr*>(image.data() + header->e_shoff);
    const auto fits = [&image](const Elf64_Shdr& section) {
      return section.sh_offset <= image.size() &&
             section.sh_size <= image.size() - section.sh_offset;
    };
    for (std::size_t i = 0; i < header->e_shnum; ++i) {
      const auto& section = sections[i];
      if (section.sh_type != SHT_DYNSYM) {
        continue;
      }
      if (!fits(section) || section.sh_link >= header->e_shnum ||
          !fits(sections[section.sh_link])) {
        error = "interpose generation has a malformed dynamic symbol table";
        return false;
      }
      symbol_section = i;
      symbols = {reinterpret_cast<const Elf64_Sym*>(image.data() + section.sh_offset),
                 section.sh_size / sizeof(Elf64_Sym)};
      names = reinterpret_cast<const char*>(image.data() + sections[section.sh_link].sh_offset);
      names_size = sections[section.sh_link].sh_size;
    }
    if (symbols.empty()) {
      error = "interpose generation has no dynamic symbol table";
      return false;
    }
    const auto* programs = reinterpret_cast<const Elf64_Phdr*>(image.data() + header->e_phoff);
    for (std::size_t i = 0; i < header->e_phnum; ++i) {
      if (programs[i].p_type == PT_GNU_RELRO) {
        relro_begin = programs[i].p_vaddr;
        relro_end = programs[i].p_vaddr + programs[i].p_memsz;
      }
    }
    return true;
  }

  [[nodiscard]] const char* name(const Elf64_Sym& symbol) const noexcept {
    return symbol.st_name < names_size ? names + symbol.st_name : nullptr;
  }
};

// The number of entries in a loaded image's dynamic symbol table, read
// from its hash table.
std::size_t dynamic_symbol_count(const Elf64_Word* gnu_hash, const Elf64_Word* sysv_hash) {
  if (sysv_hash != nullptr) {
    return sysv_hash[1];
  }
  if (gnu_hash == nullptr) {
    return 0;
  }
  const std::uint32_t bucket_count = gnu_hash[0];
  const std::uint32_t first = gnu_hash[1];
  const std::uint32_t bloom_words = gnu_hash[2];
  const auto* buckets = reinterpret_cast<const std::uint32_t*>(
      reinterpret_cast<const std::uint64_t*>(gnu_hash + 4) + bloom_words);
  const std::uint32_t* chains = buckets + bucket_count;
  std::uint32_t last = 0;
  for (std::uint32_t i = 0; i < bucket_count; ++i) {
    last = std::max(last, buckets[i]);
  }
  if (last < first) {
    return first;
  }
  while ((chains[last - first] & 1U) == 0) {
    ++last;
  }
  return last + 1;
}

bool set_protection(std::uintptr_t address, int protection) {
  return mprotect(reinterpret_cast<void*>(page_of(address)), getpagesize(), protection) == 0;
}

// Points every GOT or absolute data reference to an object both images
// define at the host's object, so singletons, guards and vtables keep one
// identity across generations.
bool bind_data(const interpose_host& host, const dynamic_view& view,
               std::span<const std::uint8_t> image, std::uintptr_t base, std::size_t& rebound,
               std::string& error) {
  for (std::size_t s = 0; s < view.header->e_shnum; ++s) {
    const auto& section = view.sections[s];
    if (section.sh_type != SHT_RELA || section.sh_link != view.symbol_section) {
      continue;
    }
    if (section.sh_offset > image.size() || section.sh_size > image.size() - section.sh_offset) {
      error = "interpose generation has a malformed relocation table";
      return false;
    }
    const std::span relocations{
        reinterpret_cast<const Elf64_Rela*>(image.data() + section.sh_offset),
        section.sh_size / sizeof(Elf64_Rela)};
    for (const auto& relocation : relocations) {
      const auto type = ELF64_R_TYPE(relocation.r_info);
      const auto index = ELF64_R_SYM(relocation.r_info);
      if ((type != R_AARCH64_GLOB_DAT && type != R_AARCH64_ABS64) || index >= view.symbols.size()) {
        continue;
      }
      const auto& symbol = view.symbols[index];
      const char* name = view.name(symbol);
      if (symbol.st_shndx == SHN_UNDEF || ELF64_ST_TYPE(symbol.st_info) != STT_OBJECT ||
          name == nullptr) {
        continue;
      }
      void* object = host.find(name);
      if (object == nullptr) {
        continue;
      }
      const std::uintptr_t slot = base + relocation.r_offset;
      const bool relro =
          relocation.r_offset >= view.relro_begin && relocation.r_offset < view.relro_end;
      if (relro && !set_protection(slot, PROT_READ | PROT_WRITE)) {
        error = std::string{"cannot bind '"} + name + "' to the host: " + std::strerror(errno);
        return false;
      }
      *reinterpret_cast<std::uintptr_t*>(slot) =
          reinterpret_cast<std::uintptr_t>(object) + relocation.r_addend;
      if (relro) {
        set_protection(slot, PROT_READ);
      }
      ++rebound;
    }
  }
  return true;
}

} // namespace

interpose_host::interpose_host(const std::string& soname) {
  handle_ = dlopen(soname.c_str(), RTLD_NOW | RTLD_NOLOAD);
  if (handle_ == nullptr) {
    throw std::runtime_error("Android interpose: host library '" + soname + "' is not loaded");
  }
  // Any symbol the dynamic linker resolves inside the host locates its image.
  struct query {
    void* handle;
    std::uintptr_t base = 0;
    std::span<const std::uint8_t> build_id;
    const Elf64_Dyn* dynamic;
  } found{handle_, 0, {}, nullptr};
  dl_iterate_phdr(
      [](dl_phdr_info* info, std::size_t, void* data) {
        auto& wanted = *static_cast<query*>(data);
        void* handle =
            info->dlpi_name != nullptr ? dlopen(info->dlpi_name, RTLD_NOW | RTLD_NOLOAD) : nullptr;
        if (handle != nullptr) {
          dlclose(handle);
        }
        if (handle != wanted.handle) {
          return 0;
        }
        wanted.base = info->dlpi_addr;
        for (std::size_t i = 0; i < info->dlpi_phnum; ++i) {
          const auto& program = info->dlpi_phdr[i];
          if (program.p_type == PT_DYNAMIC) {
            wanted.dynamic = reinterpret_cast<const Elf64_Dyn*>(info->dlpi_addr + program.p_vaddr);
          }
          if (program.p_type != PT_NOTE || !wanted.build_id.empty()) {
            continue;
          }
          const std::span notes{
              reinterpret_cast<const std::uint8_t*>(info->dlpi_addr + program.p_vaddr),
              static_cast<std::size_t>(program.p_memsz)};
          wanted.build_id =
              ::neko::detail::find_gnu_build_id(notes, static_cast<std::size_t>(program.p_align));
        }
        return 1;
      },
      &found);
  if (found.base == 0) {
    dlclose(handle_);
    throw std::runtime_error("Android interpose: cannot locate host library '" + soname + "'");
  }
  if (found.build_id.empty()) {
    dlclose(handle_);
    throw std::runtime_error("Android interpose: host library '" + soname +
                             "' has no GNU build ID; link it with --build-id");
  }
  base_ = found.base;
  identity_ = ::neko::detail::format_host_identity(found.build_id);
  index_function_sizes(found.dynamic);
}

// Bionic leaves dynamic-section addresses unrelocated; glibc relocates them.
void interpose_host::index_function_sizes(const Elf64_Dyn* dynamic) {
  if (dynamic == nullptr) {
    return;
  }
  const auto at = [this](Elf64_Addr value) {
    return value < base_ ? base_ + value : static_cast<std::uintptr_t>(value);
  };
  const Elf64_Sym* symbols = nullptr;
  const Elf64_Word* gnu_hash = nullptr;
  const Elf64_Word* sysv_hash = nullptr;
  for (const auto* entry = dynamic; entry->d_tag != DT_NULL; ++entry) {
    switch (entry->d_tag) {
    case DT_SYMTAB:
      symbols = reinterpret_cast<const Elf64_Sym*>(at(entry->d_un.d_ptr));
      break;
    case DT_GNU_HASH:
      gnu_hash = reinterpret_cast<const Elf64_Word*>(at(entry->d_un.d_ptr));
      break;
    case DT_HASH:
      sysv_hash = reinterpret_cast<const Elf64_Word*>(at(entry->d_un.d_ptr));
      break;
    default:
      break;
    }
  }
  if (symbols == nullptr) {
    return;
  }
  const std::size_t count = dynamic_symbol_count(gnu_hash, sysv_hash);
  for (std::size_t i = 0; i < count; ++i) {
    const auto& symbol = symbols[i];
    if (ELF64_ST_TYPE(symbol.st_info) == STT_FUNC && symbol.st_shndx != SHN_UNDEF &&
        symbol.st_size != 0) {
      function_sizes_.emplace(base_ + symbol.st_value, symbol.st_size);
    }
  }
}

std::size_t interpose_host::function_size(const void* entry) const noexcept {
  const auto found = function_sizes_.find(reinterpret_cast<std::uintptr_t>(entry));
  return found == function_sizes_.end() ? 0 : found->second;
}

interpose_host::~interpose_host() {
  dlclose(handle_);
}

void* interpose_host::find(const char* name) const noexcept {
  void* symbol = dlsym(handle_, name);
  return image_base(symbol) == base_ ? symbol : nullptr;
}

std::unique_ptr<wasm::entry_redirector> prepare_interpose(const interpose_host& host,
                                                          std::span<const std::uint8_t> image,
                                                          void* handle, std::string& error) {
  dynamic_view view;
  if (!view.parse(image, error)) {
    return nullptr;
  }
  std::uintptr_t base = 0;
  for (const auto& symbol : view.symbols) {
    const char* name = view.name(symbol);
    if (symbol.st_shndx != SHN_UNDEF && name != nullptr && *name != '\0') {
      base = image_base(dlsym(handle, name));
      if (base != 0) {
        break;
      }
    }
  }
  if (base == 0) {
    error = "interpose generation defines no dynamic symbol";
    return nullptr;
  }

  std::size_t rebound = 0;
  if (!bind_data(host, view, image, base, rebound, error)) {
    return nullptr;
  }

  // Weak definitions are inline functions and template instances copied
  // from headers; the host keeps its own. Every strong function the host
  // also defines becomes an entry.
  std::vector<redirector::patch> patches;
  std::size_t new_functions = 0;
  for (const auto& symbol : view.symbols) {
    const char* name = view.name(symbol);
    if (ELF64_ST_TYPE(symbol.st_info) != STT_FUNC || symbol.st_shndx == SHN_UNDEF ||
        ELF64_ST_BIND(symbol.st_info) != STB_GLOBAL || name == nullptr) {
      continue;
    }
    void* entry = host.find(name);
    if (entry == nullptr) {
      ++new_functions;
      continue;
    }
    const auto* words = static_cast<const std::uint32_t*>(entry);
    const std::span body{words, host.function_size(entry) / sizeof(std::uint32_t)};
    const char* refusal = nullptr;
    switch (classify_entry({words, entry_patch_words}, body)) {
    case entry_verdict::reserved:
    case entry_verdict::redirected:
    case entry_verdict::overwritable:
      break;
    case entry_verdict::too_short:
      refusal = "is shorter than the 16-byte redirect";
      break;
    case entry_verdict::calls_in_entry:
      refusal = "calls out within its first 12 bytes";
      break;
    case entry_verdict::branch_into_entry:
      refusal = "branches back into its first 16 bytes";
      break;
    }
    if (refusal != nullptr) {
      error = std::string{"host entry '"} + name + "' " + refusal +
              "; build the host with -fpatchable-function-entry=4";
      return nullptr;
    }
    const std::uintptr_t target = base + symbol.st_value;
    patches.push_back({reinterpret_cast<std::uintptr_t>(entry),
                       {aarch64_ldr_x16_literal, aarch64_br_x16, static_cast<std::uint32_t>(target),
                        static_cast<std::uint32_t>(target >> 32)},
                       {}});
  }
  return std::make_unique<redirector>(std::move(patches), new_functions, rebound);
}

} // namespace neko::android
