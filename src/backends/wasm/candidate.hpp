#pragma once

#include <neko/detail/wasm_module_descriptor.hpp>

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace neko::wasm {

// Outcome of one redirecting commit. A failed write restores every entry the
// commit already wrote; only a failed restore leaves mixed live code.
enum class redirect_commit : std::uint8_t { committed, rolled_back, rollback_failed };

// Activation supplied by an image that redirects live host entries itself,
// instead of publishing entry addresses for registered slots. Everything
// fallible except the entry writes happens before the image is delivered.
class entry_redirector {
public:
  virtual ~entry_redirector() = default;
  // Caller keeps reloadable code quiescent. Must not allocate or throw.
  [[nodiscard]] virtual redirect_commit commit() noexcept = 0;
  [[nodiscard]] virtual std::size_t redirected_count() const noexcept = 0;
  [[nodiscard]] virtual std::size_t new_function_count() const noexcept = 0;
  [[nodiscard]] virtual std::size_t rebound_data_count() const noexcept = 0;
};

// Owns one loader reference. Destruction releases uncommitted references;
// keep_resident makes code survive all C++ handles until the page closes.
class module_image {
public:
  virtual ~module_image() = default;
  [[nodiscard]] virtual const module_header* descriptor() const noexcept = 0;
  virtual void keep_resident() noexcept = 0;
  // Non-null only for images built for redirect activation.
  [[nodiscard]] virtual entry_redirector* redirector() noexcept { return nullptr; }
};

// Outcome classification supplied by the loader for an imageless result.
enum class module_load_status : std::uint8_t { loaded, load_failed, digest_mismatch };

struct module_load_result {
  std::unique_ptr<module_image> image;
  std::string message;
  // Digest mismatches classify as `integrity` failures; every other
  // imageless result is an ordinary load failure.
  module_load_status status = module_load_status::loaded;
};

class module_loader {
public:
  using completion = std::function<void(module_load_result)>;
  virtual ~module_loader() = default;
  // Own the path, expected SHA-256, and completion until delivering exactly
  // one result on the calling event loop. The digest must be verified
  // against the fetched bytes before instantiation when the loader has
  // them; loaders without byte access cannot fake that guarantee.
  virtual void open(std::string path, std::string_view sha256, completion complete) = 0;
};

// How an activated generation reaches its callers: through registered slots
// that receive the descriptor's entry addresses, or by the image redirecting
// the host's own entries, which it discovers itself.
enum class activation_kind : std::uint8_t { slots, redirect };

struct module_contract {
  std::string abi_id;
  // Exact ordered membership; abi_id also covers each entry's signature.
  // Empty for redirect activation, whose image discovers its entries.
  std::vector<std::string> entries;
  // Expected SHA-256 of the artifact bytes: 64 lowercase hex digits. The
  // contract never trusts an unverified artifact.
  std::string sha256;
  activation_kind activation = activation_kind::slots;
};

enum class candidate_status : std::uint8_t { loading, ready, rejected, cancelled, activated };
enum class candidate_error : std::uint8_t {
  none,
  invalid_contract,
  load_failed,
  integrity,
  missing_descriptor,
  incompatible,
  invalid_descriptor,
};

class prepared_module {
public:
  [[nodiscard]] module_function entry(std::string_view name) const noexcept;
  // Slot entries, or the host entries a redirecting image rewrote.
  [[nodiscard]] std::size_t entry_count() const noexcept;
  // Non-null for redirect activation.
  [[nodiscard]] const entry_redirector* redirector() const noexcept { return redirector_; }

private:
  friend class candidate;
  friend class active_module;
  struct owned_entry {
    std::string name;
    module_function address;
  };
  std::unique_ptr<module_image> image_;
  std::vector<owned_entry> entries_;
  entry_redirector* redirector_ = nullptr;
};

// Single-event-loop object. Preparation never invokes a behavior entry.
// Destroying or cancelling it discards late results, without cancelling I/O.
class candidate {
public:
  candidate(module_loader& loader, std::string path, module_contract contract);
  candidate(candidate_error error, std::string message);
  ~candidate();
  candidate(candidate&&) noexcept;
  candidate& operator=(candidate&&) noexcept;
  candidate(const candidate&) = delete;
  candidate& operator=(const candidate&) = delete;

  [[nodiscard]] candidate_status status() const noexcept;
  [[nodiscard]] candidate_error error() const noexcept;
  [[nodiscard]] std::string_view message() const noexcept;
  // The prepared entry count of a ready candidate, otherwise zero.
  [[nodiscard]] std::size_t ready_entry_count() const noexcept;
  void cancel() noexcept;

private:
  friend class active_module;
  struct state;
  std::shared_ptr<state> state_;
};

enum class activation_result : std::uint8_t {
  activated,
  refused,         // not ready or already consumed; nothing changed
  rolled_back,     // a redirect write failed and every earlier write was undone
  rollback_failed, // a redirect write failed and live code could not be restored
};

class active_module {
public:
  // Caller keeps all reloadable code quiescent for this call. Only an
  // activated result installs a current module. An incomplete rollback pins the
  // candidate image but invalidates both the candidate and the current view.
  [[nodiscard]] activation_result activate(candidate& prepared) noexcept;
  [[nodiscard]] std::shared_ptr<const prepared_module> current() const noexcept;

private:
  std::shared_ptr<prepared_module> current_;
};

} // namespace neko::wasm
