#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include <backends/android/entry_transaction.hpp>

namespace {
using neko::android::entry_transaction;
using neko::wasm::redirect_commit;

// Only the protection and cache operations are simulated. The transaction
// copies and restores the actual words in these two initially RX pages.
struct test_pages {
  static constexpr std::size_t page_size = 64;
  alignas(page_size) std::array<std::uint32_t, 32> words{};
  std::array<bool, 2> rx{true, true};
  std::array<unsigned, 2> opens{};
  std::array<unsigned, 2> closes{};
  int denied_page = -1;
  unsigned deny_close_from = 0;
  unsigned deny_close_through = 0;
  unsigned flushes = 0;

  std::uintptr_t address(std::size_t word) {
    return reinterpret_cast<std::uintptr_t>(&words[word]);
  }
  std::size_t index(void* page) {
    return (reinterpret_cast<std::uintptr_t>(page) - address(0)) / page_size;
  }
  bool make_writable(void* page) {
    const auto i = index(page);
    ++opens[i];
    if (denied_page == static_cast<int>(i)) {
      return false;
    }
    rx[i] = false;
    return true;
  }
  bool restore_rx(void* page) {
    const auto i = index(page);
    const auto call = ++closes[i];
    if (i == 1 && call >= deny_close_from && call <= deny_close_through) {
      return false;
    }
    rx[i] = true;
    return true;
  }
  void flush(std::byte*, std::size_t) { ++flushes; }
};
} // namespace

TEST_CASE("an interpose generation restores exactly its dirty prefix") {
  test_pages pages;
  pages.words.fill(7);
  const auto previous = pages.words;
  entry_transaction change{pages.page_size};
  change.add(pages.address(4), {1, 2, 3, 4});
  change.add(pages.address(20), {5, 6, 7, 8});
  SUBCASE("a failure before the first write leaves nothing to undo") {
    pages.denied_page = 0;
    REQUIRE(change.commit(pages) == redirect_commit::rolled_back);
    CHECK(pages.opens[0] == 1);
    CHECK(pages.opens[1] == 0);
    CHECK(pages.flushes == 0);
  }
  SUBCASE("an untouched entry on a persistently unwritable page is never restored") {
    pages.denied_page = 1;
    REQUIRE(change.commit(pages) == redirect_commit::rolled_back);
    CHECK(pages.opens[1] == 1);
    CHECK(pages.flushes == 2);
  }
  SUBCASE("a copied entry is included even when restoring RX failed") {
    pages.deny_close_from = pages.deny_close_through = 1;
    REQUIRE(change.commit(pages) == redirect_commit::rolled_back);
    CHECK(pages.flushes == 4);
  }
  CHECK(pages.words == previous);
  CHECK(pages.rx[0]);
  CHECK(pages.rx[1]);
  pages.denied_page = -1;
  REQUIRE(change.commit(pages) == redirect_commit::committed);
  CHECK(pages.words[4] == 1);
  CHECK(pages.words[20] == 5);
}

TEST_CASE("rollback continues to earlier pages after one page cannot be restored") {
  test_pages pages;
  pages.words.fill(7);
  entry_transaction change{pages.page_size};
  change.add(pages.address(0), {1, 2, 3, 4});
  change.add(pages.address(16), {5, 6, 7, 8});
  pages.deny_close_from = 1;
  pages.deny_close_through = 2;
  REQUIRE(change.commit(pages) == redirect_commit::rollback_failed);
  CHECK(pages.words[0] == 7);
  CHECK(pages.rx[0]);
  CHECK_FALSE(pages.rx[1]);
}

TEST_CASE("aliases and an entry spanning two pages roll back in reverse write order") {
  test_pages pages;
  pages.words.fill(7);
  const auto previous = pages.words;
  entry_transaction change{pages.page_size};
  change.add(pages.address(12), {1, 2, 3, 4});
  change.add(pages.address(12), {5, 6, 7, 8});
  change.add(pages.address(15), {9, 10, 11, 12});
  CHECK(change.entry_count() == 3);
  pages.denied_page = 1;
  REQUIRE(change.commit(pages) == redirect_commit::rolled_back);
  CHECK(pages.words == previous);
  CHECK(pages.rx[0]);
  CHECK(pages.rx[1]);
  CHECK(pages.opens[0] == 6);
  CHECK(pages.opens[1] == 1);
}
