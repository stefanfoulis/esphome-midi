#pragma once

#include <cstdint>

namespace esphome {
namespace midi {

/// Rate-limits a stream of values to at most one publish per `interval_ms`,
/// with leading + trailing edges:
///   - leading: the first value of a burst is published immediately;
///   - trailing: the most recent value held during a window is published when
///     the window elapses, so the final "resting" position always lands.
///
/// Usage: feed incoming values with submit(); call tick() every loop and
/// publish `out` when it returns true. interval_ms == 0 disables throttling
/// (every submitted value publishes on the next tick).
template<typename T>
class PublishThrottle {
 public:
  void set_interval(uint32_t interval_ms) { this->interval_ms_ = interval_ms; }
  uint32_t get_interval() const { return this->interval_ms_; }

  /// Record the latest value. Cheap; does not publish. The held value is
  /// superseded by later submits within the same window.
  void submit(T value) {
    this->pending_ = value;
    this->has_pending_ = true;
  }

  /// Called every loop with the current time. Returns true and fills `out`
  /// when a held value is due to publish (leading edge for the first value,
  /// then one per elapsed window).
  bool tick(uint32_t now_ms, T &out) {
    if (!this->has_pending_)
      return false;
    if (this->interval_ms_ == 0 || !this->started_ ||
        (now_ms - this->last_ms_) >= this->interval_ms_) {
      out = this->pending_;
      this->last_ms_ = now_ms;
      this->started_ = true;
      this->has_pending_ = false;
      return true;
    }
    return false;
  }

 private:
  uint32_t interval_ms_{50};
  uint32_t last_ms_{0};
  T pending_{};
  bool has_pending_{false};
  bool started_{false};  // first value always publishes (leading edge)
};

}  // namespace midi
}  // namespace esphome
