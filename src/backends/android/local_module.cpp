#include "local_module.hpp"

#include "interpose.hpp"

#include <android/dlext.h>
#include <dlfcn.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <base/file.hpp>
#include <base/sha256.hpp>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <memory>

namespace neko::android {
namespace {
class local_image final : public wasm::module_image {
public:
  ~local_image() override {
    if (handle) {
      dlclose(handle);
    }
  }
  const wasm::module_header* descriptor() const noexcept override {
    const auto get =
        reinterpret_cast<wasm::descriptor_function>(dlsym(handle, "neko_android_descriptor"));
    return get ? get() : nullptr;
  }
  void keep_resident() noexcept override { handle = nullptr; }
  wasm::entry_redirector* redirector() noexcept override { return redirect.get(); }
  void* handle = nullptr;
  std::unique_ptr<wasm::entry_redirector> redirect;
};

struct mapped_file {
  void* data;
  std::size_t size;
  ~mapped_file() { munmap(data, size); }
};

wasm::module_load_result load(const std::filesystem::path& path, std::string_view digest,
                              const interpose_host* host) {
  if (!path.is_absolute() || path.extension() != ".so") {
    return {nullptr, "Android reload requires an absolute shared library path"};
  }
  std::unique_ptr<std::FILE, decltype(&std::fclose)> file{std::fopen(path.c_str(), "rbe"),
                                                          &std::fclose};
  if (!file) {
    return {nullptr, std::strerror(errno)};
  }
  const int fd = fileno(file.get());
  struct stat st{};
  if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size <= 0) {
    return {nullptr, "expected a nonempty regular Android module"};
  }
  const auto size = static_cast<std::size_t>(st.st_size);
  void* mapped = mmap(nullptr, size, PROT_READ, MAP_PRIVATE, fd, 0);
  if (mapped == MAP_FAILED) {
    return {nullptr, std::strerror(errno)};
  }
  const mapped_file bytes{mapped, size};
  if (::neko::detail::sha256_hex({static_cast<const std::uint8_t*>(bytes.data), bytes.size}) !=
      digest) {
    return {nullptr, "Android module digest mismatch", wasm::module_load_status::digest_mismatch};
  }
  // Use the verified inode even if the pathname has since been replaced.
  android_dlextinfo info{};
  info.flags = ANDROID_DLEXT_USE_LIBRARY_FD;
  info.library_fd = fd;
  auto image = std::make_unique<local_image>();
  image->handle = android_dlopen_ext(path.c_str(), RTLD_NOW | RTLD_LOCAL, &info);
  if (!image->handle) {
    return {nullptr, dlerror()};
  }
  if (host != nullptr) {
    std::string error;
    image->redirect = prepare_interpose(
        *host, {static_cast<const std::uint8_t*>(bytes.data), bytes.size}, image->handle, error);
    if (!image->redirect) {
      return {nullptr, std::move(error)};
    }
  }
  return {std::move(image), {}};
}
} // namespace

void local_module_loader::open(std::string path, std::string_view digest, completion complete) {
  complete(load(path, digest, host_));
}

void local_manifest_fetcher::fetch(std::string path, completion complete) {
  auto text = ::neko::detail::read_file_if_present(path);
  if (text) {
    complete({true, std::move(*text), {}});
  } else {
    complete({false, {}, "Android manifest unavailable: " + path});
  }
}
} // namespace neko::android
