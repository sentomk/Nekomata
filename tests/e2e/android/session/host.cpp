#include <chrono>
#include <cstdio>
#include <filesystem>
#include <neko/detail/wasm_registration.hpp>
#include <neko/neko.hpp>
#include <stdexcept>
#include <thread>

namespace {
constexpr std::string_view names[] = {"advance"};
neko::wasm::detail::group_record group{"counter", "latest", "counter-v1", names};
neko::android::plt_slot<int(int*)> advance{"counter", "advance"};

void require(bool ok, const char* message) {
  if (!ok) {
    throw std::runtime_error(message);
  }
}

void consume(neko::reload_session& session, const std::filesystem::path& root, int sequence,
             neko::reload_error_code expected) {
  std::filesystem::copy_file(root / ("offer" + std::to_string(sequence)), root / "staging",
                             std::filesystem::copy_options::overwrite_existing);
  std::filesystem::rename(root / "staging", root / "latest");
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{8};
  while (std::chrono::steady_clock::now() < deadline) {
    const auto result = session.update();
    if (!result.events.empty()) {
      const auto& event = result.events.front();
      require(result.events.size() == 1 && event.code == expected, event.message.c_str());
      require(event.group_id == "counter" && event.generation_id == std::to_string(sequence),
              "wrong generation");
      require(result.any_applied() == (expected == neko::reload_error_code::none), "wrong status");
      return;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds{10});
  }
  throw std::runtime_error("no generation observed");
}
} // namespace

extern "C" int run_reload_test(const char* device_root) {
  try {
    const std::filesystem::path root{device_root};
    std::filesystem::remove(root / "latest");
    neko::wasm::detail::register_group(group);
    neko::reload_session session{neko::android::create_backend(root)};
    session.watch();
    int state = 0;
    consume(session, root, 1, neko::reload_error_code::none);
    require(advance(&state) == 1, "baseline failed");
    auto previous = advance.target;
    consume(session, root, 2, neko::reload_error_code::none);
    require(advance(&state) == 3, "second generation lost state");
    consume(session, root, 3, neko::reload_error_code::incompatible);
    require(advance(&state) == 5, "rejected ABI changed active behavior");
    consume(session, root, 4, neko::reload_error_code::integrity);
    require(advance(&state) == 7, "rejected digest changed active behavior");
    consume(session, root, 5, neko::reload_error_code::none);
    require(previous(&state) == 8 && advance(&state) == 9, "pinned entry or recovery failed");
    require(session.snapshot().applied == 3 && session.snapshot().rejected == 2, "wrong counters");
    session.unwatch();
    std::puts("Android arm64 reload passed");
    return 0;
  } catch (const std::exception& e) {
    std::fprintf(stderr, "%s\n", e.what());
    return 1;
  }
}
