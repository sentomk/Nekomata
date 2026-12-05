// Drives interpose generations into a live host: direct, member and virtual
// calls from never-reloaded code reach each generation while a background
// thread keeps calling it, and shared data keeps one identity.
#include "hot.hpp"

#include <neko/neko.hpp>

#include <sys/mman.h>

#include <atomic>
#include <cerrno>
#include <chrono>
#include <cinttypes>
#include <condition_variable>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <limits>
#include <mutex>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>

namespace {
// The observer may also change page protections. Only fail an RX transition
// on the calling thread, after it has copied the replacement bytes.
thread_local std::size_t rx_until_failure = 0;
thread_local void* failed_page = nullptr;
} // namespace

extern "C" int __real_mprotect(void*, std::size_t, int);
extern "C" int __wrap_mprotect(void* address, std::size_t length, int protection) {
  if (protection == (PROT_READ | PROT_EXEC) && rx_until_failure != 0 && --rx_until_failure == 0) {
    failed_page = address;
    errno = EACCES;
    return -1;
  }
  return __real_mprotect(address, length, protection);
}

namespace {

bool is_rx(void* address) {
  std::ifstream maps("/proc/self/maps");
  std::string line;
  const auto page = reinterpret_cast<std::uintptr_t>(address);
  while (std::getline(maps, line)) {
    std::uintptr_t begin = 0, end = 0;
    char permissions[5]{};
    if (std::sscanf(line.c_str(), "%" SCNxPTR "-%" SCNxPTR " %4s", &begin, &end, permissions) ==
            3 &&
        page >= begin && page < end) {
      return std::string_view{permissions}.substr(0, 3) == "r-x";
    }
  }
  return false;
}

void require(bool ok, const std::string& message) {
  if (!ok) {
    throw std::runtime_error(message);
  }
}

// Keeps calling reloadable code; update() runs only while it is parked.
class worker {
public:
  worker() : thread_([this] { run(); }) {}
  ~worker() {
    {
      const std::lock_guard lock(mutex_);
      stop_ = true;
      pause_ = false;
    }
    wake_.notify_all();
    thread_.join();
  }
  void pause() {
    std::unique_lock lock(mutex_);
    pause_ = true;
    wake_.wait(lock, [this] { return parked_; });
  }
  void resume() {
    {
      const std::lock_guard lock(mutex_);
      pause_ = false;
    }
    wake_.notify_all();
  }
  long iterations() const { return iterations_; }
  int last_area() const { return last_area_; }

private:
  void run() {
    hot::counter counter;
    const hot::square square(5);
    for (;;) {
      {
        std::unique_lock lock(mutex_);
        if (pause_) {
          parked_ = true;
          wake_.notify_all();
          wake_.wait(lock, [this] { return !pause_; });
          parked_ = false;
        }
        if (stop_) {
          return;
        }
      }
      counter.tick();
      last_area_ = hot::call_area(square);
      ++iterations_;
    }
  }
  std::mutex mutex_;
  std::condition_variable wake_;
  bool pause_ = false;
  bool parked_ = false;
  bool stop_ = false;
  std::atomic<long> iterations_{0};
  std::atomic<int> last_area_{0};
  std::thread thread_;
};

neko::update_event consume(neko::reload_session& session, worker& background,
                           const std::filesystem::path& root, int offer) {
  const auto source = root / ("offer" + std::to_string(offer));
  std::ifstream manifest(source);
  std::string field;
  std::string generation_id;
  while (manifest >> field && field != "generation_id") {
    manifest.ignore(std::numeric_limits<std::streamsize>::max(), '\n');
  }
  require(static_cast<bool>(manifest >> std::quoted(generation_id)), "missing generation ID");
  std::filesystem::copy_file(source, root / "staging",
                             std::filesystem::copy_options::overwrite_existing);
  std::filesystem::rename(root / "staging", root / "hot/latest");
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{8};
  while (std::chrono::steady_clock::now() < deadline) {
    background.pause();
    const auto result = session.update();
    background.resume();
    if (!result.events.empty()) {
      require(result.events.size() == 1, "one event expected");
      const auto& event = result.events.front();
      require(event.group_id == "hot" && event.generation_id == generation_id, "wrong generation");
      return event;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds{10});
  }
  throw std::runtime_error("no generation observed for offer " + std::to_string(offer));
}

void check_generation(int generation, hot::counter& counter, long& expected_tick,
                      const hot::square& old_square, void* host_vtable, int& expected_count,
                      worker& background) {
  const std::string at = " in generation " + std::to_string(generation);
  require(hot::generation() == generation, "direct call missed the generation" + at);
  expected_tick += generation * 100;
  require(counter.tick() == expected_tick, "member call on an old object" + at);
  require(hot::call_area(old_square) == 25 + generation * 1000,
          "virtual call on an old object" + at);
  const auto* fresh = hot::make_square(6);
  require(*reinterpret_cast<void* const*>(fresh) == host_vtable,
          "new code built an object with its own vtable" + at);
  require(hot::call_area(*fresh) == 36 + generation * 1000, "virtual call on a new object" + at);
  require(hot::registry_address() == hot::registry_address_from_core(),
          "the inline singleton was duplicated" + at);
  expected_count += 10;
  require(hot::record_event() == expected_count && hot::registry_count() == expected_count,
          "inline singleton state did not continue" + at);
  // A static local to the reloaded file belongs to each generation.
  require(hot::session_state::instance().id == 0, "file-local state unexpectedly survived" + at);
  const long before = background.iterations();
  std::this_thread::sleep_for(std::chrono::milliseconds{50});
  require(background.iterations() > before && background.last_area() == 25 + generation * 1000,
          "the background thread did not run the generation" + at);
}

int run(const std::filesystem::path& root) {
  std::filesystem::remove(root / "hot/latest");
  hot::session_state::instance().id = 42;
  for (int i = 0; i < 3; ++i) {
    hot::record_event();
  }
  hot::counter counter;
  long expected_tick = counter.tick();
  const hot::square old_square(5);
  void* const host_vtable = *reinterpret_cast<void* const*>(&old_square);
  int expected_count = 3;
  require(hot::generation() == 0 && hot::call_area(old_square) == 25 &&
              hot::registry_count() == expected_count,
          "baseline");

  neko::reload_session session{neko::android::create_interpose_backend(
      {root, "libinterpose_host.so", {{"hot", "hot/latest"}}})};
  session.watch();
  worker background;

  std::size_t redirects = 0;
  for (int generation = 1; generation <= 2; ++generation) {
    const auto event = consume(session, background, root, generation);
    require(event.status == neko::update_status::applied, event.message);
    redirects = event.redirected_function_count;
    require(redirects >= 8, "too few redirected entries");
    require(event.new_function_count == 0, "unexpected new functions");
    require(event.rebound_data_count >= 3, "singleton and vtables were not bound to the host");
    check_generation(generation, counter, expected_tick, old_square, host_vtable, expected_count,
                     background);
  }

  // Offer 3 was built against another host; offer 4 has a corrupt digest.
  // Both are rejected and generation 2 stays live.
  require(consume(session, background, root, 3).code == neko::reload_error_code::incompatible,
          "a generation for another host was not rejected as incompatible");
  require(consume(session, background, root, 4).code == neko::reload_error_code::integrity,
          "a corrupt generation was not rejected for integrity");
  require(hot::generation() == 2, "a rejected generation changed live code");

  const auto previous = session.snapshot().managed_groups.front().last_applied_generation;
  rx_until_failure = redirects;
  const auto rejected = consume(session, background, root, 5);
  require(rejected.status == neko::update_status::rejected &&
              rejected.code == neko::reload_error_code::commit_failed,
          "expected a rolled-back commit");
  require(failed_page && is_rx(failed_page), "rollback did not restore RX");
  require(hot::generation() == 2 && hot::call_area(old_square) == 2025,
          "rollback did not restore generation 2");
  require(session.snapshot().managed_groups.front().last_applied_generation == previous,
          "a rejected generation changed the reported active generation");
  require(consume(session, background, root, 6).status == neko::update_status::applied,
          "could not apply a good generation after rollback");
  require(hot::generation() == 1 && hot::call_area(old_square) == 1025,
          "recovery did not switch both functions");

  const auto snapshot = session.snapshot();
  require(snapshot.applied == 3 && snapshot.rejected == 3, "wrong counters");
  session.unwatch();
  std::puts("Android arm64 interpose reload passed");
  return 0;
}

} // namespace

int main(int argc, char** argv) {
  if (argc != 2) {
    return 2;
  }
  try {
    return run(argv[1]);
  } catch (const std::exception& error) {
    std::fprintf(stderr, "%s\n", error.what());
    return 1;
  }
}
