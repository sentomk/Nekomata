#pragma once

#include "candidate.hpp"
#include "manifest_fetcher.hpp"

#include <protocol/wasm_offer.hpp>

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>

namespace neko::wasm {

// Lexically joins the offer's relative artifact path to the manifest URL's
// directory. Manifest URLs carry no query parameters; artifact paths are
// relative portable paths by codec validation.
[[nodiscard]] std::string resolve_artifact_url(std::string_view manifest_url,
                                               std::string_view artifact_path);

enum class offer_event_kind : std::uint8_t {
  offer_accepted,        // superseding offer handed to a fresh candidate
  offer_ignored,         // stale or duplicate sequence
  offer_conflict,        // one sequence slot claimed by two identities
  manifest_invalid,      // fetched text rejected by the offer codec
  manifest_fetch_failed, // transport failure; polling continues
};

struct offer_event {
  offer_event_kind kind = offer_event_kind::offer_ignored;
  std::string message;
};

/// Report one preparation event through `neko::log`. Accepted and ignored
/// offers log as info; conflicts and manifest problems as warnings.
void log_offer_event(const offer_event& event);

// Polls one stable manifest URL and turns superseding offers into loading
// candidates. Single-event-loop object with at most one manifest fetch
// outstanding; poll() is a no-op while one is pending, so the caller owns
// the polling cadence. Ordering follows `compare_wasm_offers` against the
// last accepted offer: a superseding offer replaces the pending candidate,
// and acceptance is delivery bookkeeping, not a promise the candidate will
// validate. A nonempty `expected_group` pins the watched group: offers for
// any other group are ignored without becoming the ordering reference. The
// application keeps the safe point and activates through `active_module`.
class offer_poller {
public:
  using event_callback = std::function<void(const offer_event&)>;

  offer_poller(module_loader& loader, manifest_fetcher& fetcher, std::string manifest_url,
               event_callback on_event = {}, std::string expected_group = {},
               module_contract expected_contract = {},
               std::string_view format = ::neko::detail::wasm_offer_format_name);
  ~offer_poller();
  offer_poller(const offer_poller&) = delete;
  offer_poller& operator=(const offer_poller&) = delete;

  void poll();

  // The candidate for the newest accepted offer, or null.
  [[nodiscard]] candidate* pending() noexcept;
  [[nodiscard]] const candidate* pending() const noexcept;
  // The last accepted offer, or null.
  [[nodiscard]] const ::neko::detail::wasm_offer* accepted() const noexcept;

private:
  struct state;
  std::shared_ptr<state> state_;
};

/// Forward an event to `sink` unless it repeats the kind and message of the
/// previous event this wrapper received. A steady manifest re-delivers its
/// current offer on every poll, and a missing one fails on every poll; each
/// wrapper keeps such a stream to one report per change.
[[nodiscard]] offer_poller::event_callback suppress_repeats(offer_poller::event_callback sink);

/// The diagnostics callback for build-discovered groups, whose registrations
/// carry no page-side observer: `log_offer_event` without repeats.
[[nodiscard]] offer_poller::event_callback make_offer_logger();

} // namespace neko::wasm
