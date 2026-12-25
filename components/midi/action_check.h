#pragma once

#include <cstdint>

namespace esphome {
namespace midi {

/// Detects whether Home Assistant's ESPHome integration accepts this
/// device's Home Assistant actions (the "Allow the device to perform Home
/// Assistant actions" option) — by watching for a response, rather than
/// trusting the option's state. If the option is off, HA silently drops
/// every action: it never replies, it just logs and files a Repair issue on
/// its side, so a `sync:` surface looks dead with no on-device hint.
/// Platform-independent (no ESPHome includes, `now_ms` passed in) so it is
/// host-unit-testable like EchoProbe.
///
/// A "check" is one outgoing action that the caller marks with a call_id
/// (ESPHome's action-response protocol): if actions are allowed, HA always
/// answers that call_id, success or failure, so any response at all proves
/// ALLOWED (a failure response still means HA executed the call — e.g. an
/// unknown entity_id — the caller logs that failure itself). If actions are
/// blocked, HA answers nothing, so a response that never arrives proves
/// BLOCKED — except a single dropped send or a disconnect can look exactly
/// the same (a weak link can drop a TCP write ESPHome gives no feedback on;
/// see on_not_sent), so BLOCKED needs two consecutive timeouts with nothing
/// else in between; one timeout alone is inconclusive and just schedules a
/// quick re-check. There is no way to cancel a registered call_id, so
/// marking an action is deliberately rare: once after every connect (the
/// option can only change via a reload, which reconnects), and, while
/// blocked, once an hour as insurance — never while already allowed, since
/// nothing but a reconnect can make an allowed device become blocked.
class ActionCheck {
 public:
  // How long a marked action may go unanswered, while still connected,
  // before its silence is treated as a verdict: comfortably above normal API
  // round-trip time, short enough that a real block is noticed promptly.
  static constexpr uint32_t RESPONSE_TIMEOUT_MS = 10000;
  // Re-check cadence while blocked: bounds the leaked response callback (one
  // per check, since ESPHome has no way to unregister it) to about one per
  // hour for as long as the option stays off.
  static constexpr uint32_t BLOCKED_RECHECK_MS = 3600000;
  // Re-check cadence after a single timed-out check: not a verdict by itself
  // (see the class comment), but worth confirming again soon rather than
  // waiting out the full hourly cadence.
  static constexpr uint32_t RETRY_AFTER_TIMEOUT_MS = 30000;
  // A client that just connected may not be HA yet (a plain `esphome logs`
  // viewer also counts as "connected"), and even HA itself only subscribes
  // to state — the signal `connected` is based on — shortly after its own
  // connect. A check sent in either window can never be answered, so none is
  // sent until the connection has held for this long.
  static constexpr uint32_t CONNECT_SETTLE_MS = 5000;

  /// True when the next outgoing action should carry a call_id: connected
  /// (and has been, continuously, for CONNECT_SETTLE_MS), no check already
  /// outstanding, and a check is due (first ever, just reconnected, one
  /// timeout in with the 30s retry elapsed, or — confirmed blocked — the
  /// hourly re-check has elapsed).
  bool want_check(uint32_t now_ms, bool connected) const {
    if (!connected || this->outstanding_)
      return false;
    if (static_cast<int32_t>(now_ms - this->connected_since_ms_) < static_cast<int32_t>(CONNECT_SETTLE_MS))
      return false;
    if (!this->ever_checked_ || this->pending_recheck_)
      return true;
    if (this->timeout_streak_ == 1)
      return static_cast<int32_t>(now_ms - this->last_check_ms_) >= static_cast<int32_t>(RETRY_AFTER_TIMEOUT_MS);
    return this->blocked_ && this->has_result_ &&
           static_cast<int32_t>(now_ms - this->last_check_ms_) >= static_cast<int32_t>(BLOCKED_RECHECK_MS);
  }

  /// Call once, right after sending the action that `want_check` approved,
  /// with the call_id assigned to it.
  void on_sent(uint32_t call_id, uint32_t now_ms) {
    this->outstanding_ = true;
    this->outstanding_call_id_ = call_id;
    this->sent_ms_ = now_ms;
    this->last_check_ms_ = now_ms;
    this->ever_checked_ = true;
    this->pending_recheck_ = false;
    // want_check only approves a check while connected, so sending one is
    // itself proof the connection is up — this keeps poll()'s own connected
    // tracking correct even if on_sent() lands before poll() ever runs (e.g.
    // the very first loop() iteration: an entity can react to its first MIDI
    // message, and so send its first action, before the loop reaches its
    // own poll() call).
    this->connected_ = true;
    this->poll_started_ = true;
  }

  /// Call for every action-response callback that fires. Responses for any
  /// id but the outstanding check are ignored — they are ordinary action
  /// responses, not the check's. `success` is whether HA's own execution of
  /// the service call succeeded; either way, a response at all means actions
  /// are allowed.
  void on_response(uint32_t call_id, bool success) {
    if (!this->outstanding_ || call_id != this->outstanding_call_id_)
      return;
    (void) success;  // a failure still proves ALLOWED; the caller logs it
    this->outstanding_ = false;
    this->resolve_(false);
  }

  /// Call instead of `on_sent` when the caller learns the marked action was
  /// never actually sent to a client (e.g. ESPHome 2026.12+ reporting no
  /// subscriber took it, or the API layer itself failing the callback with
  /// "Not sent"/"Disconnected" — the caller treats both the same way).
  /// Nothing was learned — not even a non-response — so this must not
  /// produce a verdict: it just gives the check back so the next
  /// opportunity can try again, right away, and — like a disconnect — resets
  /// the timeout streak, since whatever is happening to this connection is a
  /// fresh start rather than evidence toward BLOCKED.
  void on_not_sent(uint32_t call_id) {
    if (!this->outstanding_ || call_id != this->outstanding_call_id_)
      return;
    this->outstanding_ = false;
    this->pending_recheck_ = true;
    this->timeout_streak_ = 0;
  }

  /// Call every loop with the current API connection state.
  void poll(uint32_t now_ms, bool connected) {
    if (!this->poll_started_) {
      // The very first observation only establishes the baseline: there is
      // no prior state to compare against, so it can never be a genuine
      // connect/disconnect transition.
      this->poll_started_ = true;
      if (connected)
        this->connected_since_ms_ = now_ms;
    } else if (connected && !this->connected_) {
      // Only a reconnect can flip the HA-side option's effect (it requires a
      // config entry reload), so that is the one event worth re-checking for
      // on its own, regardless of the current verdict. It also restarts the
      // settle window: the new connection needs its own time to subscribe.
      this->pending_recheck_ = true;
      this->connected_since_ms_ = now_ms;
    } else if (!connected && this->connected_) {
      // A disconnect is a fresh start: whatever the timeout streak was
      // tracking toward, it no longer applies to the connection that
      // reconnect will bring up. If a check was outstanding, its response
      // can never arrive: discard it rather than let it time out into a
      // false verdict. The reconnect branch above schedules a fresh check.
      this->outstanding_ = false;
      this->timeout_streak_ = 0;
    }
    this->connected_ = connected;

    if (this->outstanding_ && connected &&
        static_cast<int32_t>(now_ms - this->sent_ms_) >= static_cast<int32_t>(RESPONSE_TIMEOUT_MS)) {
      this->outstanding_ = false;
      // One timeout is inconclusive (a single dropped frame on a noisy link
      // looks identical — see the class comment): only two in a row, with
      // nothing else resetting the streak in between, resolve BLOCKED.
      if (++this->timeout_streak_ >= 2)
        this->resolve_(true);
    }
  }

  /// True once a check has resolved BLOCKED and not yet resolved ALLOWED.
  bool blocked() const { return this->blocked_; }
  /// False until the first check has resolved (response or timeout);
  /// blocked() defaults to false until then, i.e. "assume allowed" rather
  /// than warning before a single action has even been sent.
  bool has_result() const { return this->has_result_; }
  /// Returns true once (and clears the flag) when the first check resolves
  /// or blocked() changed since the last call — the caller's single hook for
  /// logging and (un)setting the status warning. The first result counts so
  /// a clean "allowed" state is published too, not left unknown.
  bool take_changed() {
    const bool c = this->changed_;
    this->changed_ = false;
    return c;
  }

 private:
  void resolve_(bool blocked) {
    // Every resolution — ALLOWED from a response, or BLOCKED from the second
    // consecutive timeout — starts the next streak-tracking episode fresh.
    this->timeout_streak_ = 0;
    if (!this->has_result_) {
      this->has_result_ = true;
      this->changed_ = true;
    }
    if (this->blocked_ != blocked) {
      this->blocked_ = blocked;
      this->changed_ = true;
    }
  }

  bool poll_started_{false};
  bool connected_{false};
  uint32_t connected_since_ms_{0};
  bool ever_checked_{false};
  bool pending_recheck_{false};

  bool outstanding_{false};
  uint32_t outstanding_call_id_{0};
  uint32_t sent_ms_{0};
  uint32_t last_check_ms_{0};
  uint8_t timeout_streak_{0};  // consecutive unanswered checks, no response/reset in between

  bool blocked_{false};
  bool has_result_{false};
  bool changed_{false};
};

}  // namespace midi
}  // namespace esphome
