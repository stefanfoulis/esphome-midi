#pragma once

#include "esphome/components/switch/switch.h"
#include "../midi_component.h"
#include "../publish_throttle.h"

namespace esphome::midi {

/// Bidirectional MIDI Control Change <-> ESPHome Switch (on/off).
///
/// Receive: incoming CC matching cc_ + channel_ sets state (>= 64 = on).
/// Send:    HA toggling the switch transmits CC (on = 127, off = 0) to the
///          device, driving the physical button's LED. write_state() only fires
///          on HA/automation writes, so there is no receive->send loop.
class MidiSwitch : public switch_::Switch, public MidiMessageListener {
 public:
  void set_parent(MidiComponent *parent) { this->parent_ = parent; }
  void set_control_change(uint8_t cc) { this->cc_ = cc; }
  void set_channel(uint8_t channel) { this->channel_ = channel; }  // 1-16

  void handle_message(const MidiMessage &msg) override {
    if (msg.type == MidiMessageType::CONTROL_CHANGE && msg.data1 == this->cc_ &&
        msg.channel == this->channel_ - 1) {
      this->throttle_.submit(msg.data2 >= 64);
    }
  }

  void resend_state() override {
    if (this->parent_ != nullptr) {
      this->parent_->send_control_change(this->channel_, this->cc_, this->state ? 127 : 0);
    }
  }

  void set_publish_throttle(uint32_t interval_ms) override { this->throttle_.set_interval(interval_ms); }
  void loop_publish(uint32_t now_ms) override {
    bool out;
    if (this->throttle_.tick(now_ms, out))
      this->publish_state(out);
  }

 protected:
  // Defined in midi_switch.cpp where MidiComponent is a complete type.
  void write_state(bool state) override;

  MidiComponent *parent_{nullptr};
  uint8_t cc_{0};
  uint8_t channel_{1};  // 1-16
  PublishThrottle<bool> throttle_;
};

}  // namespace esphome::midi
