#pragma once

#include <backends/wasm/candidate.hpp>
#include <backends/wasm/manifest_fetcher.hpp>

namespace neko::android {
class interpose_host;

// Loads verified local generations. With a host, every generation is
// prepared for redirect activation against it before it is delivered.
class local_module_loader final : public wasm::module_loader {
public:
  local_module_loader() = default;
  explicit local_module_loader(const interpose_host& host) : host_(&host) {}
  void open(std::string path, std::string_view digest, completion complete) override;

private:
  const interpose_host* host_ = nullptr;
};

class local_manifest_fetcher final : public wasm::manifest_fetcher {
public:
  void fetch(std::string path, completion complete) override;
};
} // namespace neko::android
