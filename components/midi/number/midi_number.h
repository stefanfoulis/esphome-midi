#pragma once

#include <cmath>
#include <string>
#include "esphome/components/number/number.h"
#include "esphome/core/hal.h"
#include "../midi_component.h"
#include "../publish_throttle.h"
#include "../sync_engine.h"

namespace esphome::midi {

/// Bidirectional MIDI Control Change <-> ESPHome Number.
///
/// Receive: an incoming CC matching cc_ + channel_ updates the entity state
///          (publish_state only — never echoed back to the device).
/// Send:    HA setting the value transmits a CC to the device, driving motor
///          faders / encoder LED rings. control() is only called on HA/automation
///          writes, so there is no receive->send feedback loop.
///
/// Optional `sync:` (Part 2): make this number both *command* and *follow* a
/// Home Assistant entity (e.g. a light's brightness) directly on the device,
/// off the HA automation engine. The SyncEngine holds the absolute scaling +
/// command throttle + IDLE/ACTIVE state machine; this class is just the I/O:
///   - physical CC / UI drag -> engine.notify_device() -> throttled light command
///   - light state change     -> engine.notify_follow() -> motor/ring re-asserted
///                                                          (gated while moving)
class MidiNumber : public number::Number, public MidiMessageListener {
 public:
  void set_parent(MidiComponent *parent) { this->parent_ = parent; }
  void set_control_change(uint8_t cc) { this->cc_ = cc; }
  void set_channel(uint8_t channel) { this->channel_ = channel; }  // 1-16

  // --- sync configuration (called from Python codegen when `sync:` present) --
  void set_sync_entity(const std::string &entity) {
    this->sync_entity_ = entity;
    this->has_sync_ = true;
  }
  void set_sync_attribute(const std::string &attr) { this->sync_attr_ = attr; }
  void set_sync_source_range(float min, float max) { this->engine_.set_source_range(min, max); }
  void set_sync_target_range(float min, float max) {
    this->engine_.set_target_range(min, max);
    this->target_min_ = min;
    this->target_max_ = max;
  }
  void set_sync_command_throttle(uint32_t ms) { this->engine_.set_command_throttle(ms); }
  void set_sync_active_timeout(uint32_t ms) { this->engine_.set_active_timeout(ms); }
  void set_sync_settle_timeout(uint32_t ms) { this->engine_.set_settle_timeout(ms); }
  void set_sync_reconcile_threshold(float v) { this->engine_.set_reconcile_threshold(v); }
  /// on_off=true (brightness): source bottom -> light.turn_off, and light-off
  /// follows the surface to the bottom. on_off=false (color temp etc.): always
  /// turn_on with the attribute; the surface holds position while the light is
  /// off.
  void set_sync_on_off(bool v) { this->sync_on_off_ = v; }
  /// media_player kind: command media_player.volume_set (float 0..1) instead
  /// of light.turn_on, and follow the attribute only (player state ignored —
  /// a missing attribute while off/unavailable simply holds the fader).
  void set_sync_media_player(bool v) { this->sync_media_ = v; }

  void handle_message(const MidiMessage &msg) override {
    if (msg.type == MidiMessageType::CONTROL_CHANGE && msg.data1 == this->cc_ &&
        msg.channel == this->channel_ - 1) {
      const float value = this->from_midi_(msg.data2);
      this->throttle_.submit(value);  // device -> HA state (high fidelity)
      if (this->has_sync_)
        this->engine_.notify_device(value, millis());  // device -> light command
    }
  }

  void resend_state() override {
    if (this->parent_ != nullptr && !std::isnan(this->state)) {
      this->parent_->send_control_change(this->channel_, this->cc_, this->to_midi_(this->state));
    }
  }

  // Subscribe to the followed entity (sync feature). Defined in the .cpp where
  // the API headers are available; no-op when `sync:` is absent.
  void setup_sync() override;

  void set_publish_throttle(uint32_t interval_ms) override { this->throttle_.set_interval(interval_ms); }
  void loop_publish(uint32_t now_ms) override {
    float out;
    if (this->throttle_.tick(now_ms, out))
      this->publish_state(out);
    if (this->has_sync_)
      this->service_sync_(now_ms);
  }

 protected:
  // Defined in midi_number.cpp where MidiComponent is a complete type.
  void control(float value) override;

  // Sync internals (midi_number.cpp). All no-ops / unreferenced without `sync:`.
  void service_sync_(uint32_t now_ms);            ///< drain engine decisions each loop
  void apply_surface_(float source_value);        ///< follow -> move motor/ring (no engine notify)
  void send_light_command_(float target_value);   ///< command -> HA service call
  void on_follow_state_(const std::string &state);
  void on_follow_attribute_(const std::string &value);
  void recompute_follow_();

  /// Map a HA value (traits min..max) to a 0-127 MIDI value.
  uint8_t to_midi_(float value) const {
    const float min = this->traits.get_min_value();
    const float max = this->traits.get_max_value();
    float frac = (max > min) ? (value - min) / (max - min) : 0.0f;
    if (frac < 0.0f)
      frac = 0.0f;
    if (frac > 1.0f)
      frac = 1.0f;
    return static_cast<uint8_t>(frac * 127.0f + 0.5f);
  }

  /// Map a 0-127 MIDI value to a HA value (traits min..max).
  float from_midi_(uint8_t midi) const {
    const float min = this->traits.get_min_value();
    const float max = this->traits.get_max_value();
    return min + (static_cast<float>(midi) / 127.0f) * (max - min);
  }

  MidiComponent *parent_{nullptr};
  uint8_t cc_{0};
  uint8_t channel_{1};  // 1-16
  PublishThrottle<float> throttle_;

  // --- sync state ---
  bool has_sync_{false};
  std::string sync_entity_;
  std::string sync_attr_{"brightness"};
  bool sync_on_off_{true};
  bool sync_media_{false};
  SyncEngine engine_;
  float target_min_{0.0f};
  float target_max_{255.0f};

  // Followed-entity tracking (target domain).
  bool follow_on_{false};
  bool have_follow_state_{false};
  float follow_attr_{0.0f};
  bool have_follow_attr_{false};
};

}  // namespace esphome::midi
