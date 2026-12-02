#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include "backends/android/entry_patch.hpp"

#include <cstdint>
#include <vector>

namespace {

using neko::android::classify_entry;
using neko::android::entry_verdict;

constexpr std::uint32_t sub_sp = 0xd10043ff;    // sub sp, sp, #16
constexpr std::uint32_t stp_fp_lr = 0xa9007bfd; // stp x29, x30, [sp]
constexpr std::uint32_t mov_fp = 0x910003fd;    // mov x29, sp
constexpr std::uint32_t mov_w0 = 0x52800020;    // mov w0, #1
constexpr std::uint32_t ldp_fp_lr = 0xa9407bfd; // ldp x29, x30, [sp]
constexpr std::uint32_t add_sp = 0x910043ff;    // add sp, sp, #16
constexpr std::uint32_t ret = 0xd65f03c0;
constexpr std::uint32_t blr_x8 = 0xd63f0100;

// A direct branch at word `from` to word `to`.
std::uint32_t b(int from, int to) {
  return 0x14000000U | (static_cast<std::uint32_t>(to - from) & 0x03ffffffU);
}
std::uint32_t bl(int from, int to) {
  return 0x94000000U | (static_cast<std::uint32_t>(to - from) & 0x03ffffffU);
}
std::uint32_t b_ne(int from, int to) {
  return 0x54000001U | ((static_cast<std::uint32_t>(to - from) & 0x7ffffU) << 5);
}
std::uint32_t cbz_w0(int from, int to) {
  return 0x34000000U | ((static_cast<std::uint32_t>(to - from) & 0x7ffffU) << 5);
}
std::uint32_t tbnz_w0_bit0(int from, int to) {
  return 0x37000000U | ((static_cast<std::uint32_t>(to - from) & 0x3fffU) << 5);
}

entry_verdict classify(const std::vector<std::uint32_t>& body) {
  return classify_entry(body, body);
}

} // namespace

TEST_CASE("a NOP sled or an earlier redirect is patchable without its size") {
  const std::vector<std::uint32_t> sled{0xd503201f, 0xd503201f, 0xd503201f, 0xd503201f};
  CHECK(classify_entry(sled, {}) == entry_verdict::reserved);
  const std::vector<std::uint32_t> redirect{0x58000050, 0xd61f0200, 0x1234, 0};
  CHECK(classify_entry(redirect, {}) == entry_verdict::redirected);
}

TEST_CASE("an ordinary frame prologue can be overwritten") {
  CHECK(classify({sub_sp, stp_fp_lr, mov_fp, mov_w0, ldp_fp_lr, add_sp, ret}) ==
        entry_verdict::overwritable);
}

TEST_CASE("an unknown or short body is refused") {
  const std::vector<std::uint32_t> entry{mov_w0, ret, sub_sp, stp_fp_lr};
  CHECK(classify_entry(entry, {}) == entry_verdict::too_short);
  CHECK(classify_entry(entry, std::span{entry}.first(2)) == entry_verdict::too_short);
}

TEST_CASE("a call in the first three words is refused") {
  CHECK(classify({sub_sp, bl(1, 40), mov_fp, mov_w0, ret}) == entry_verdict::calls_in_entry);
  CHECK(classify({sub_sp, stp_fp_lr, blr_x8, mov_w0, ret}) == entry_verdict::calls_in_entry);
  // A call in the fourth word returns past the redirect.
  CHECK(classify({sub_sp, stp_fp_lr, mov_fp, bl(3, 40), ret}) == entry_verdict::overwritable);
}

TEST_CASE("a branch back into the replaced words is refused") {
  CHECK(classify({sub_sp, stp_fp_lr, mov_fp, mov_w0, ret, b_ne(5, 2)}) ==
        entry_verdict::branch_into_entry);
  CHECK(classify({mov_w0, mov_w0, mov_w0, mov_w0, cbz_w0(4, 1), ret}) ==
        entry_verdict::branch_into_entry);
  CHECK(classify({mov_w0, mov_w0, mov_w0, mov_w0, tbnz_w0_bit0(4, 3), ret}) ==
        entry_verdict::branch_into_entry);
  CHECK(classify({mov_w0, b(1, 3), mov_w0, mov_w0, ret}) == entry_verdict::branch_into_entry);
}

TEST_CASE("branches to the entry itself or past the redirect are allowed") {
  CHECK(classify({sub_sp, stp_fp_lr, mov_fp, mov_w0, b_ne(4, 0), cbz_w0(5, 4), b(6, -100), ret}) ==
        entry_verdict::overwritable);
}
