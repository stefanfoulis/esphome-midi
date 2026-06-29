#pragma once

#include "esphome/components/binary_sensor/binary_sensor.h"
#include "../midi_component.h"
#include "../publish_throttle.h"

namespace esphome::midi {

// IMPORTANT: unscoped enum — ESPHome codegen emits midi::CONNECTION / midi::NOTE.
enum MidiBinarySensorType : uint8_t {
  CONNECTION = 0,  // tracks active sensing timeout
  NOTE = 1,        // note on/off → true/false
  CONTROL_CHANGE = 2,  // CC matching cc_; value >= 64 -> on
};

/// ESPHome binary sensor driven by MIDI events.
///
/// - CONNECTION type: publish_state() is called by MidiComponent when the
///   active sensing connection state changes.
/// - NOTE type: true on Note On (velocity > 0), false on Note Off or
///   Note On with velocity 0.
/// - CONTROL_CHANGE type: true when the matching CC's value >= 64 (handles a
///   momentary 127/0 button such as an encoder push).
class MidiBinarySensor : public binary_sensor::BinarySensor, public MidiMessageListener, public MidiConnectionListener {
 public:
  void set_sensor_type(MidiBinarySensorType type) { this->sensor_type_ = type; }
  void set_note(uint8_t note) { this->note_ = note; }
  void set_control_change(uint8_t cc) { this->cc_ = cc; }
  void set_channel(uint8_t channel) { this->channel_ = channel; }  // 0 = any

  /// Called by MidiComponent when connection state changes.
  void on_connection(bool connected) override {
    if (this->sensor_type_ == CONNECTION) {
      this->publish_state(connected);
    }
  }

  void handle_message(const MidiMessage &msg) override {
    if (this->channel_ != 0 && msg.channel != this->channel_ - 1) {
      return;
    }
    if (this->sensor_type_ == NOTE) {
      if (msg.data1 != this->note_) {
        return;
      }
      if (msg.type == MidiMessageType::NOTE_ON) {
        // Note On with velocity 0 is equivalent to Note Off per MIDI spec.
        this->throttle_.submit(msg.data2 > 0);
      } else if (msg.type == MidiMessageType::NOTE_OFF) {
        this->throttle_.submit(false);
      }
    } else if (this->sensor_type_ == CONTROL_CHANGE) {
      if (msg.type == MidiMessageType::CONTROL_CHANGE && msg.data1 == this->cc_) {
        this->throttle_.submit(msg.data2 >= 64);
      }
    }
  }

  void set_publish_throttle(uint32_t interval_ms) override { this->throttle_.set_interval(interval_ms); }
  void loop_publish(uint32_t now_ms) override {
    bool out;
    if (this->throttle_.tick(now_ms, out))
      this->publish_state(out);
  }

 protected:
  MidiBinarySensorType sensor_type_{CONNECTION};
  uint8_t note_{0};
  uint8_t cc_{0};
  uint8_t channel_{0};  // 0 = any channel
  PublishThrottle<bool> throttle_;
};

}  // namespace esphome::midi
