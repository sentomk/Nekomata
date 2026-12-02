#include <neko/android.hpp>
#include <neko/backend.hpp>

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

std::vector<wasm::group_registration> groups_for(const std::filesystem::path& root) {
  auto groups = wasm::detail::discover_groups();
  for (auto& group : groups) {
    const std::filesystem::path relative{group.manifest_url};
    if (relative.is_absolute() ||
        std::find(relative.begin(), relative.end(), "..") != relative.end()) {
      throw std::invalid_argument("Android manifest must be relative to the module root");
    }
    group.manifest_url = (root / relative).string();
  }
  return groups;
}

class android_session final : public backend::session_driver {
public:
  explicit android_session(const std::filesystem::path& root)
      : groups_(groups_for(root)),
        session_(loader_, fetcher_, scheduler_, groups_, "nekomata-android") {
    wasm::detail::validate_plt_slots(groups_);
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

  void watch() override {
    const std::lock_guard lock(mutex_);
    wasm::detail::validate_plt_slots(groups_);
    session_.watch();
    wake_.notify_one();
  }
  void watch(std::string_view id) override {
    const std::lock_guard lock(mutex_);
    wasm::detail::validate_plt_slots(groups_);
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
  std::vector<wasm::group_registration> groups_;
  local_module_loader loader_;
  local_manifest_fetcher fetcher_;
  scheduler scheduler_;
  wasm::managed_session session_;
  mutable std::mutex mutex_;
  std::condition_variable wake_;
  bool stopping_ = false;
  std::exception_ptr failure_;
  std::thread worker_;
};
} // namespace

backend_handle create_backend(const std::filesystem::path& root) {
  return backend::make_handle(std::make_unique<android_session>(std::filesystem::absolute(root)));
}

backend_handle create_backend() {
  return create_backend(std::filesystem::current_path());
}
} // namespace neko::android
