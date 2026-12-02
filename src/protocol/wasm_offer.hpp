#pragma once

#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace neko::detail {

/// One browser reload generation: a single immutable WASM artifact with its
/// digest, and the ordered entry set the application will activate. Paths
/// are portable lexical paths relative to the manifest location; this value
/// never fetches or opens them. Build provenance rows are deliberately
/// absent until a consumer exists.
struct wasm_offer {
  std::string group_id;
  std::uint64_t sequence = 0;
  std::string generation_id;
  /// Declared identity covering entry signatures and persistent state
  /// layout; checked against the module descriptor before activation.
  std::string abi_id;
  std::string artifact_path;
  std::string sha256;
  std::vector<std::string> entries;

  bool operator==(const wasm_offer&) const = default;
};

enum class wasm_offer_error_code : std::uint8_t {
  invalid_format,
  unsupported_version,
  unknown_directive,
  malformed_value,
  unexpected_value,
  duplicate_field,
  missing_field,
  invalid_field,
  duplicate_entry,
};

class wasm_offer_error final : public std::runtime_error {
public:
  wasm_offer_error(wasm_offer_error_code code, std::size_t line, const std::string& message);

  [[nodiscard]] wasm_offer_error_code code() const noexcept { return code_; }
  [[nodiscard]] std::size_t line() const noexcept { return line_; }

private:
  wasm_offer_error_code code_;
  std::size_t line_;
};

inline constexpr std::string_view wasm_offer_format_name = "nekomata-wasm";
inline constexpr std::string_view android_offer_format_name = "nekomata-android";
/// Android generations whose entries are discovered from the module itself:
/// the offer names no entries and `abi_id` identifies the host library build.
inline constexpr std::string_view android_interpose_offer_format_name =
    "nekomata-android-interpose";
inline constexpr std::uint64_t wasm_offer_format_version = 1;

/// True when offers in `format` carry no entry rows because the consumer
/// discovers entries from the module.
[[nodiscard]] bool offer_format_discovers_entries(std::string_view format) noexcept;

[[nodiscard]] std::string_view wasm_offer_error_code_name(wasm_offer_error_code code) noexcept;

/// Validates an offer value without accessing the network or filesystem.
void validate_wasm_offer(const wasm_offer& offer, std::string_view source = "<memory>",
                         std::string_view format = wasm_offer_format_name);

/// Parses and serializes the canonical line-oriented offer payload.
[[nodiscard]] wasm_offer parse_wasm_offer(std::string_view text,
                                          std::string_view source = "<memory>",
                                          std::string_view format = wasm_offer_format_name);
[[nodiscard]] std::string serialize_wasm_offer(const wasm_offer& offer,
                                               std::string_view format = wasm_offer_format_name);

/// Delivery ordering decision for an incoming offer against the last offer a
/// consumer has seen, or none. A strictly greater sequence supersedes; an
/// equal sequence must repeat the identical offer, because one sequence
/// slot belongs to exactly one immutable generation; a lower sequence is
/// stale. The consumer pins the group separately: this comparison is
/// sequence and identity only.
enum class wasm_offer_ordering : std::uint8_t {
  supersede,
  duplicate,
  stale,
  conflict,
};

[[nodiscard]] wasm_offer_ordering compare_wasm_offers(const wasm_offer& incoming,
                                                      const wasm_offer* last) noexcept;

} // namespace neko::detail
