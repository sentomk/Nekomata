#include <neko/android.hpp>
#include <neko/backend.hpp>

#include "interpose.hpp"
#include "local_module.hpp"
#include <algorithm>
#include <atomic>
#include <backends/wasm/registration.hpp>
#include <chrono>
#include <condition_variable>
#include <exception>
#include <list>
#include <mutex>
#include <thread>
#include <utility>

namespace neko::android {
namespace {
std::atomic_flag active = ATOMIC_FLAG_INIT;

struct session_claim {
  session_claim() {
    if (active.test_and_set()) {
      throw std::logic_error("Android backend: only one reload session may be active");
    }
  }
  ~session_claim() { active.clear(); }
};

class scheduler final : public wasm::poll_scheduler {
  using callbacks = std::list<std::function<void()>>;
  struct subscription final : wasm::poll_subscription {
    subscription(callbacks& list, std::function<void()> callback)
        : owner(list), position(owner.insert(owner.end(), std::move(callback))) {}
    ~subscription() override { owner.erase(position); }
    callbacks& owner;
    callbacks::iterator position;
  };
  callbacks pending_;

public:
  std::unique_ptr<wasm::poll_subscription> repeat(std::function<void()> callback) override {
    return std::make_unique<subscription>(pending_, std::move(callback));
  }
  void poll() {
    for (const auto& callback : pending_) {
      callback();
    }
  }
};

std::string under_root(const std::filesystem::path& root, const std::filesystem::path& relative) {
  if (relative.empty() || relative.is_absolute() ||
      std::find(relative.begin(), relative.end(), "..") != relative.end()) {
    throw std::invalid_argument("Android manifest must be relative to the module root");
  }
  return (root / relative).string();
}

std::vector<wasm::group_registration> groups_for(const std::filesystem::path& root) {
  auto groups = wasm::detail::discover_groups();
  for (auto& group : groups) {
    group.manifest_url = under_root(root, group.manifest_url);
  }
  return groups;
}

std::vector<wasm::group_registration> interpose_groups(const interpose_options& options,
                                                       const std::string& host_identity) {
  if (options.groups.empty()) {
    throw std::invalid_argument("Android interpose: at least one reload group is required");
  }
  std::vector<wasm::group_registration> groups;
  for (const auto& group : options.groups) {
    wasm::module_contract expected{host_identity, {}, {}};
    expected.activation = wasm::activation_kind::redirect;
    groups.push_back({group.group_id, under_root(options.root, group.manifest_path),
                      wasm::make_offer_logger(), std::move(expected)});
  }
  return groups;
}

class android_session final : public backend::session_driver {
public:
  explicit android_session(const std::filesystem::path& root)
      : groups_(groups_for(root)), session_(loader_, fetcher_, scheduler_, groups_,
                                            ::neko::detail::android_offer_format_name) {
    wasm::detail::validate_plt_slots(groups_);
    worker_ = std::thread([this] { observe(); });
  }

  // Interpose sessions redirect the host's own entries; no slots take part.
  explicit android_session(const interpose_options& options)
      : host_(std::make_unique<interpose_host>(options.host_library)),
        groups_(interpose_groups(options, host_->identity())), loader_(*host_),
        session_(loader_, fetcher_, scheduler_, groups_,
                 ::neko::detail::android_interpose_offer_format_name),
        interpose_(true) {
    worker_ = std::thread([this] { observe(); });
  }

  ~android_session() override {
    {
      const std::lock_guard lock(mutex_);
      stopping_ = true;
    }
    wake_.notify_one();
    worker_.join();
  }

  void watch(std::filesystem::path path) override {
    session_.require_usable();
    session_driver::watch(std::move(path));
  }
  void watch(std::filesystem::path path, const std::filesystem::path& source) override {
    session_.require_usable();
    session_driver::watch(std::move(path), source);
  }
  void watch() override {
    const std::lock_guard lock(mutex_);
    validate_slots();
    session_.watch();
    wake_.notify_one();
  }
  void watch(std::string_view id) override {
    const std::lock_guard lock(mutex_);
    validate_slots();
    session_.watch(id);
    wake_.notify_one();
  }
  void unwatch() override {
    const std::lock_guard lock(mutex_);
    session_.unwatch();
  }
  void unwatch(std::string_view id) override {
    const std::lock_guard lock(mutex_);
    session_.unwatch(id);
  }
  update_result update() override {
    const std::unique_lock lock(mutex_, std::try_to_lock);
    if (!lock.owns_lock()) {
      session_.require_usable();
      return {};
    }
    if (failure_) {
      std::rethrow_exception(failure_);
    }
    return session_.update();
  }
  session_snapshot snapshot() const override {
    const std::lock_guard lock(mutex_);
    return session_.snapshot();
  }

private:
  void validate_slots() const {
    if (!interpose_) {
      wasm::detail::validate_plt_slots(groups_);
    }
  }

  void observe() {
    std::unique_lock lock(mutex_);
    try {
      while (!stopping_) {
        scheduler_.poll();
        wake_.wait_for(lock, std::chrono::milliseconds{100});
      }
    } catch (...) {
      failure_ = std::current_exception();
    }
  }

  session_claim claim_;
  std::unique_ptr<interpose_host> host_;
  std::vector<wasm::group_registration> groups_;
  local_module_loader loader_;
  local_manifest_fetcher fetcher_;
  scheduler scheduler_;
  wasm::managed_session session_;
  mutable std::mutex mutex_;
  std::condition_variable wake_;
  bool stopping_ = false;
  std::exception_ptr failure_;
  bool interpose_ = false;
  std::thread worker_;
};
} // namespace

backend_handle create_backend(const std::filesystem::path& root) {
  return backend::make_handle(std::make_unique<android_session>(std::filesystem::absolute(root)));
}

backend_handle create_backend() {
  return create_backend(std::filesystem::current_path());
}

backend_handle create_interpose_backend(interpose_options options) {
  options.root = std::filesystem::absolute(options.root);
  return backend::make_handle(std::make_unique<android_session>(options));
}
} // namespace neko::android
