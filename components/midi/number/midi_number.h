#pragma once

#include <cmath>
#include "esphome/components/number/number.h"
#include "../midi_component.h"
#include "../publish_throttle.h"

namespace esphome::midi {

/// Bidirectional MIDI Control Change <-> ESPHome Number.
///
/// Receive: an incoming CC matching cc_ + channel_ updates the entity state
///          (publish_state only — never echoed back to the device).
/// Send:    HA setting the value transmits a CC to the device, driving motor
///          faders / encoder LED rings. control() is only called on HA/automation
///          writes, so there is no receive->send feedback loop.
class MidiNumber : public number::Number, public MidiMessageListener {
 public:
  void set_parent(MidiComponent *parent) { this->parent_ = parent; }
  void set_control_change(uint8_t cc) { this->cc_ = cc; }
  void set_channel(uint8_t channel) { this->channel_ = channel; }  // 1-16

  void handle_message(const MidiMessage &msg) override {
    if (msg.type == MidiMessageType::CONTROL_CHANGE && msg.data1 == this->cc_ &&
        msg.channel == this->channel_ - 1) {
      this->throttle_.submit(this->from_midi_(msg.data2));
    }
  }

  void resend_state() override {
    if (this->parent_ != nullptr && !std::isnan(this->state)) {
      this->parent_->send_control_change(this->channel_, this->cc_, this->to_midi_(this->state));
    }
  }

  void set_publish_throttle(uint32_t interval_ms) override { this->throttle_.set_interval(interval_ms); }
  void loop_publish(uint32_t now_ms) override {
    float out;
    if (this->throttle_.tick(now_ms, out))
      this->publish_state(out);
  }

 protected:
  // Defined in midi_number.cpp where MidiComponent is a complete type.
  void control(float value) override;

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
};

}  // namespace esphome::midi
