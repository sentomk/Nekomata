#pragma once

#include <backends/wasm/candidate.hpp>
#include <backends/wasm/manifest_fetcher.hpp>

namespace neko::android {
class local_module_loader final : public wasm::module_loader {
public:
  void open(std::string path, std::string_view digest, completion complete) override;
};

class local_manifest_fetcher final : public wasm::manifest_fetcher {
public:
  void fetch(std::string path, completion complete) override;
};
} // namespace neko::android
