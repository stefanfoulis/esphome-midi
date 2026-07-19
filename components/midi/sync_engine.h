#pragma once

#include <cmath>
#include <cstdint>

#include "publish_throttle.h"

namespace esphome {
namespace midi {

/// Bidirectional surface <-> HA-entity sync logic, platform-independent so it
/// can be unit-tested on the host. Phases A/B/C of the Part 2 design live here:
///
///   A. Absolute scaling between the *source* domain (the surface / MIDI number,
///      e.g. 0..127) and the *target* domain (the HA attribute, e.g. brightness
///      0..255), in both directions.
///   B. A leading+trailing command throttle on the surface->entity direction so
///      a fast sweep emits at most ~1/interval and the resting value always
///      lands (reuses PublishThrottle).
///   C. An IDLE<->ACTIVE state machine: a surface move makes it ACTIVE (local
///      authority) — commands stream out while incoming follow-writes are
///      *gated* so the motor/ring never fights the hand. After active_timeout of
///      quiet it returns to IDLE and *reconciles*: re-asserts the entity's value
///      onto the surface, but only if it actually diverged (read-before-correct
///      lite — avoids motor hunting / silent for LED rings).
///
/// The engine owns no I/O. The host class feeds it events (notify_device,
/// notify_follow) and drains its decisions every loop (poll); the decisions are
/// pure values in the source/target domains. This keeps loop-avoidance robust:
/// physical input and follow-writes enter through distinct methods, so the
/// engine always knows which is which (no fragile echo-suppression window).
class SyncEngine {
 public:
  enum class State : uint8_t { IDLE, ACTIVE };

  /// One poll's worth of decisions. Either, both, or neither may be set.
  struct Action {
    bool command{false};       ///< send `command_target` (target domain) to the entity
    float command_target{0};   ///< desired entity value (e.g. brightness 0..255)
    bool apply{false};         ///< write `apply_source` (source domain) to the surface
    float apply_source{0};     ///< desired surface value (e.g. CC 0..127)
  };

  // --- configuration (called once at setup) -------------------------------
  void set_source_range(float min, float max) {
    this->source_min_ = min;
    this->source_max_ = max;
  }
  void set_target_range(float min, float max) {
    this->target_min_ = min;
    this->target_max_ = max;
  }
  void set_command_throttle(uint32_t interval_ms) { this->command_throttle_.set_interval(interval_ms); }
  void set_active_timeout(uint32_t ms) { this->active_timeout_ms_ = ms; }
  /// Reconcile only when the surface diverges from the entity by more than this
  /// many *source* units. Suppresses ±1 rounding nudges (motor hunting).
  void set_reconcile_threshold(float source_units) { this->reconcile_threshold_ = source_units; }
  /// Echo-settle window: after WE commanded the entity, its state echo may
  /// arrive late (e.g. Music Assistant volume round-trips in hundreds of ms).
  /// Reconciling against a stale held follow would yank the surface back and
  /// forth ("fighting"). Defer any follow-apply until this long after the last
  /// emitted command; a surface that never commanded applies immediately, so
  /// pure external changes still track live.
  void set_settle_timeout(uint32_t ms) { this->settle_ms_ = ms; }

  State state() const { return this->state_; }

  // --- events -------------------------------------------------------------

  /// A surface-originated change (physical move or HA-UI drag of the number):
  /// enter ACTIVE (local authority), reset the quiet timer, and queue the value
  /// for the throttled command stream. `source_value` is in the source domain.
  void notify_device(float source_value, uint32_t now_ms) {
    this->surface_source_ = source_value;
    this->state_ = State::ACTIVE;
    this->last_device_ms_ = now_ms;
    this->command_throttle_.submit(source_value);
  }

  /// The followed entity reported a new value (target domain), received at
  /// `now_ms`. While IDLE this is applied on the next poll (subject to the
  /// settle/freshness/echo gates below); while ACTIVE it is held (gated) and
  /// reconciled when the surface goes quiet.
  void notify_follow(float target_value, uint32_t now_ms) {
    this->follow_target_ = target_value;
    this->last_follow_ms_ = now_ms;
    this->has_follow_ = true;
    if (this->state_ == State::IDLE)
      this->follow_dirty_ = true;
  }

  /// Drain decisions for this loop. Handles the ACTIVE->IDLE transition (with
  /// reconcile), the command throttle (leading + trailing), and idle follow
  /// application. Returns true if `out` carries any work.
  bool poll(uint32_t now_ms, Action &out) {
    out = Action{};

    // C: quiet window elapsed -> back to IDLE, schedule a reconcile.
    if (this->state_ == State::ACTIVE && (now_ms - this->last_device_ms_) >= this->active_timeout_ms_) {
      this->state_ = State::IDLE;
      if (this->has_follow_)
        this->follow_dirty_ = true;
    }

    // B: flush the throttled command stream (surface -> entity). Runs in any
    // state; the surface is the live authority whenever it is moving.
    float src_cmd;
    if (this->command_throttle_.tick(now_ms, src_cmd)) {
      out.command = true;
      out.command_target = this->to_target_(src_cmd);
      this->last_command_ms_ = now_ms;
      this->has_commanded_ = true;
      this->push_recent_cmd_(src_cmd, now_ms);
    }

    // C: reconcile / live-follow (entity -> surface), only while IDLE. Three
    // gates protect against slow/laggy state echoes (e.g. Music Assistant
    // volume, which can lag our commands by seconds):
    //   settled — our last command is at least settle_ms old;
    //   fresh   — the held follow was RECEIVED after our last command. A
    //             pre-sweep follow is superseded truth: reconciling against it
    //             would yank the surface back to its old position.
    // A gated follow stays pending (and keeps updating) until both hold.
    const bool settled =
        !this->has_commanded_ || (now_ms - this->last_command_ms_) >= this->settle_ms_;
    const bool fresh =
        !this->has_commanded_ ||
        static_cast<int32_t>(this->last_follow_ms_ - this->last_command_ms_) >= 0;
    if (this->state_ == State::IDLE && this->follow_dirty_ && settled && fresh) {
      this->follow_dirty_ = false;
      const float desired = this->to_source_(this->follow_target_);
      if (this->is_recent_command_echo_(desired, now_ms)) {
        // Third gate: the value matches something WE recently commanded — our
        // own echo coming back (possibly of an intermediate sweep value).
        // Never a motor move; a later echo/external change re-dirties.
      } else if (std::isnan(this->surface_source_) ||
                 std::fabs(desired - this->surface_source_) > this->reconcile_threshold_) {
        // Genuine external divergence (or first-ever follow) -> re-assert.
        out.apply = true;
        out.apply_source = desired;
        this->surface_source_ = desired;  // we now know where the surface is
      }
    }

    return out.command || out.apply;
  }

  // --- scaling (exposed for testing) --------------------------------------

  /// Map a source-domain value to the target domain, clamped to [target_min,
  /// target_max].
  float to_target_(float source_value) const {
    return scale_(source_value, this->source_min_, this->source_max_, this->target_min_, this->target_max_);
  }
  /// Map a target-domain value to the source domain, clamped to [source_min,
  /// source_max].
  float to_source_(float target_value) const {
    return scale_(target_value, this->target_min_, this->target_max_, this->source_min_, this->source_max_);
  }

 protected:
  /// Linear map with clamping. Ranges may be *inverted* (min > max) on either
  /// side — e.g. target_range [6959, 2758] maps "source up" to "kelvin down"
  /// (a warmth knob). frac's numerator and denominator flip sign together for
  /// an inverted input range, so the [0,1] clamp stays valid.
  static float scale_(float v, float in_min, float in_max, float out_min, float out_max) {
    float frac = (in_max != in_min) ? (v - in_min) / (in_max - in_min) : 0.0f;
    if (frac < 0.0f)
      frac = 0.0f;
    if (frac > 1.0f)
      frac = 1.0f;
    return out_min + frac * (out_max - out_min);
  }

  // Ranges.
  float source_min_{0.0f};
  float source_max_{127.0f};
  float target_min_{0.0f};
  float target_max_{255.0f};

  // State machine.
  State state_{State::IDLE};
  uint32_t active_timeout_ms_{300};
  uint32_t last_device_ms_{0};

  // Command direction (B) + echo-settle bookkeeping.
  PublishThrottle<float> command_throttle_;
  uint32_t settle_ms_{500};
  uint32_t last_command_ms_{0};
  bool has_commanded_{false};

  // Recently-commanded values (source domain): a follow matching one of these
  // within reconcile_threshold_ is our own echo, never an external change.
  // 16 slots cover ~1.6 s of a 10/s command stream; entries expire after
  // ECHO_HORIZON_MS so a coincidentally-equal external change made much later
  // still applies.
  static constexpr uint8_t RECENT_CMDS = 16;
  static constexpr uint32_t ECHO_HORIZON_MS = 5000;
  struct RecentCmd {
    float source;
    uint32_t t;
  };

  void push_recent_cmd_(float source, uint32_t now_ms) {
    this->recent_cmds_[this->recent_cmd_head_] = RecentCmd{source, now_ms};
    this->recent_cmd_head_ = static_cast<uint8_t>((this->recent_cmd_head_ + 1) % RECENT_CMDS);
    if (this->recent_cmd_count_ < RECENT_CMDS)
      this->recent_cmd_count_++;
  }

  bool is_recent_command_echo_(float desired_source, uint32_t now_ms) const {
    for (uint8_t i = 0; i < this->recent_cmd_count_; i++) {
      const RecentCmd &c = this->recent_cmds_[i];
      if ((now_ms - c.t) <= ECHO_HORIZON_MS &&
          std::fabs(desired_source - c.source) <= this->reconcile_threshold_)
        return true;
    }
    return false;
  }

  RecentCmd recent_cmds_[RECENT_CMDS]{};
  uint8_t recent_cmd_head_{0};
  uint8_t recent_cmd_count_{0};

  // Follow direction (C).
  bool has_follow_{false};
  bool follow_dirty_{false};
  float follow_target_{0.0f};
  uint32_t last_follow_ms_{0};
  float reconcile_threshold_{1.0f};

  // Last known surface position in source units (NaN = unknown -> force apply).
  float surface_source_{NAN};
};

}  // namespace midi
}  // namespace esphome
