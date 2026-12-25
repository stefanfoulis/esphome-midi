#pragma once

#include <cstdint>

#include "midi_parser.h"

namespace esphome {
namespace midi {

/// Detects a MIDI echo loop — our own output coming back on the input,
/// e.g. a BCF2000 merge mode (S-1..S-3), a MIDI thru box, or wiring
/// crosstalk — by probing rather than by trusting the surface's declared
/// mode. Platform-independent (no ESPHome includes, `now_ms` passed in) so
/// it is host-unit-testable like SyncEngine.
///
/// The probe is a Control Change on channel 16, controller 119, whose value
/// is a nonce that changes every probe: a channel/controller real control
/// surfaces don't use, so seeing it on MIDI IN can only be our own CC
/// reflected back. One probe is outstanding at a time; the host calls
/// poll() every loop to learn when to send the next one and to drain
/// resolved outcomes, and feeds every channel-voice message through
/// on_message() first so probe traffic is consumed before it reaches the
/// channel filter or any entity.
///
/// Hysteresis avoids both false alarms (a single dropped/delayed echo marks
/// the surface clean too eagerly) and a sticky false positive (a transient
/// echo keeps output muted forever): one echoed probe is enough to declare
/// an echo (silence has no useful upper bound — better to over-mute than
/// flood), but clearing needs two consecutive clean probes.
class EchoProbe {
 public:
  // First probe only after the UART/parser have settled post-boot.
  static constexpr uint32_t INITIAL_DELAY_MS = 2000;
  // Cadence while clean: cheap insurance, not a busy poll.
  static constexpr uint32_t CLEAN_INTERVAL_MS = 60000;
  // Cadence while an echo is detected: fast enough that clearing is noticed
  // promptly (muting costs live control of the surface).
  static constexpr uint32_t ECHO_INTERVAL_MS = 5000;
  // A real echo (our own byte looping back through the surface/thru box) is a
  // local, near-instant round trip; 200ms safely covers it while staying well
  // short of the shortest probe interval, so two probes are never in flight.
  static constexpr uint32_t ECHO_WINDOW_MS = 200;

  static constexpr uint8_t PROBE_CHANNEL = 16;  // 1-indexed, like send_control_change()
  static constexpr uint8_t PROBE_CONTROLLER = 119;

  /// Called every loop. Returns true when a new probe is due, with
  /// `nonce_out` the CC value the caller must send as
  /// CC(channel 16, controller 119, nonce_out). Resolves the previous probe
  /// first if its window has lapsed without a match (clean).
  bool poll(uint32_t now_ms, uint8_t &nonce_out) {
    if (!this->started_) {
      // The first probe is due relative to when polling began, not
      // construction time (setup() and the first loop() can be far apart).
      this->started_ = true;
      this->next_probe_ms_ = now_ms + INITIAL_DELAY_MS;
      return false;
    }

    if (this->outstanding_) {
      if (this->matched_) {
        this->resolve_(true);
      } else if (static_cast<int32_t>(now_ms - this->sent_ms_) >= static_cast<int32_t>(ECHO_WINDOW_MS)) {
        this->resolve_(false);
      } else {
        return false;  // still within the echo window, outcome unknown
      }
      this->outstanding_ = false;
      this->matched_ = false;
      // The interval for the *next* probe reflects the state just resolved.
      this->next_probe_ms_ = now_ms + (this->detected_ ? ECHO_INTERVAL_MS : CLEAN_INTERVAL_MS);
    }

    if (static_cast<int32_t>(now_ms - this->next_probe_ms_) < 0)
      return false;  // not due yet

    this->nonce_ = this->next_nonce_();
    nonce_out = this->nonce_;
    this->outstanding_ = true;
    this->sent_ms_ = now_ms;
    return true;
  }

  /// Feed every channel-voice message here before any channel filter or
  /// listener sees it. Returns true if `msg` is probe-shaped (channel 16,
  /// controller 119) — such messages are always ours, never a control
  /// surface interaction, and the caller must not dispatch them further. A
  /// value matching the outstanding nonce, arriving within ECHO_WINDOW_MS of
  /// sending it, marks that probe as echoed (resolved on the next poll()).
  bool on_message(const MidiMessage &msg, uint32_t now_ms) {
    if (msg.type != MidiMessageType::CONTROL_CHANGE)
      return false;
    if (msg.channel != PROBE_CHANNEL - 1 || msg.data1 != PROBE_CONTROLLER)
      return false;

    if (this->outstanding_ && !this->matched_ && msg.data2 == this->nonce_ &&
        static_cast<int32_t>(now_ms - this->sent_ms_) <= static_cast<int32_t>(ECHO_WINDOW_MS)) {
      this->matched_ = true;
    }
    return true;
  }

  /// true once an echo has been observed and not yet cleared (2 consecutive
  /// clean probes). Meaningless before has_result() is true.
  bool detected() const { return this->detected_; }
  /// false until the first probe has resolved (match or clean timeout);
  /// detected() defaults to false until then, i.e. "assume clean" rather
  /// than muting output before a single probe has even run.
  bool has_result() const { return this->has_result_; }
  /// Returns true once (and clears the flag) when the first probe resolves or
  /// detected() changed since the last call — the caller's single hook for
  /// (un)muting and publishing. The first result counts so a "clean" state is
  /// published at all instead of staying unknown.
  bool take_changed() {
    const bool c = this->changed_;
    this->changed_ = false;
    return c;
  }

 private:
  uint8_t next_nonce_() {
    // 1..127, never 0 — a 0 value is indistinguishable from "no data" noise
    // on some wiring, and this way the nonce is also always safely non-zero
    // for any caller that treats 0 specially.
    this->nonce_ = static_cast<uint8_t>((this->nonce_ % 127) + 1);
    return this->nonce_;
  }

  void resolve_(bool echo) {
    if (!this->has_result_) {
      this->has_result_ = true;
      this->changed_ = true;
    }
    if (echo) {
      this->clean_streak_ = 0;
      if (!this->detected_) {
        this->detected_ = true;
        this->changed_ = true;
      }
    } else if (this->detected_) {
      if (++this->clean_streak_ >= 2) {
        this->detected_ = false;
        this->clean_streak_ = 0;
        this->changed_ = true;
      }
    }
  }

  bool started_{false};
  uint32_t next_probe_ms_{0};

  bool outstanding_{false};
  bool matched_{false};
  uint32_t sent_ms_{0};
  uint8_t nonce_{0};

  bool detected_{false};
  bool has_result_{false};
  bool changed_{false};
  uint8_t clean_streak_{0};
};

}  // namespace midi
}  // namespace esphome
