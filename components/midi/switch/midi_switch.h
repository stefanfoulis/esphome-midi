#pragma once

#include <string>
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
///
/// Optional `sync:`: bind the button to a Home Assistant light.
///   - Press (incoming CC): >= 64 -> light.turn_on, < 64 -> light.turn_off.
///     The BCF buttons are BCL `toggleon` (alternate 127/0) and incoming CC
///     values set their internal toggle state + LED — so the follow-writes
///     below keep the button's own idea of the state aligned, and each press
///     emits the correct *desired* state (no blind toggle).
///   - Follow (light state changed by anyone): drive the LED + switch state.
///     Follow-writes never command, so there is no loop; the BCF does not echo
///     LED writes back.
/// No state machine / throttle needed: presses are discrete, nothing motorized.
class MidiSwitch : public switch_::Switch, public MidiMessageListener {
 public:
  void set_parent(MidiComponent *parent) { this->parent_ = parent; }
  void set_control_change(uint8_t cc) { this->cc_ = cc; }
  void set_channel(uint8_t channel) { this->channel_ = channel; }  // 1-16

  void set_sync_entity(const std::string &entity) {
    this->sync_entity_ = entity;
    this->has_sync_ = true;
  }

  void handle_message(const MidiMessage &msg) override {
    if (msg.type == MidiMessageType::CONTROL_CHANGE && msg.data1 == this->cc_ &&
        msg.channel == this->channel_ - 1) {
      const bool on = msg.data2 >= 64;
      this->throttle_.submit(on);
      if (this->has_sync_)
        this->command_light_(on);
    }
  }

  void resend_state() override {
    if (this->parent_ != nullptr) {
      this->parent_->send_control_change(this->channel_, this->cc_, this->state ? 127 : 0);
    }
  }

  // Subscribe to the bound light's state. Defined in the .cpp where the API
  // headers are available; no-op when `sync:` is absent.
  void setup_sync() override;

  void set_publish_throttle(uint32_t interval_ms) override { this->throttle_.set_interval(interval_ms); }
  void loop_publish(uint32_t now_ms) override {
    bool out;
    if (this->throttle_.tick(now_ms, out))
      this->publish_state(out);
  }

 protected:
  // Defined in midi_switch.cpp where MidiComponent is a complete type.
  void write_state(bool state) override;

  // Sync internals (midi_switch.cpp).
  void command_light_(bool on);          ///< press -> light.turn_on/off
  void on_follow_state_(const std::string &state);

  MidiComponent *parent_{nullptr};
  uint8_t cc_{0};
  uint8_t channel_{1};  // 1-16
  PublishThrottle<bool> throttle_;

  bool has_sync_{false};
  std::string sync_entity_;
  bool follow_synced_{false};  // first follow-write always asserts the LED
};

}  // namespace esphome::midi
