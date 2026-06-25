#pragma once

#include "esphome/components/binary_sensor/binary_sensor.h"
#include "../midi_component.h"

namespace esphome::midi {

// IMPORTANT: unscoped enum — ESPHome codegen emits midi::CONNECTION / midi::NOTE.
enum MidiBinarySensorType : uint8_t {
  CONNECTION = 0,  // tracks active sensing timeout
  NOTE = 1,        // note on/off → true/false
};

/// ESPHome binary sensor driven by MIDI events.
///
/// - CONNECTION type: publish_state() is called by MidiComponent when the
///   active sensing connection state changes.
/// - NOTE type: true on Note On (velocity > 0), false on Note Off or
///   Note On with velocity 0.
class MidiBinarySensor : public binary_sensor::BinarySensor, public MidiMessageListener, public MidiConnectionListener {
 public:
  void set_sensor_type(MidiBinarySensorType type) { this->sensor_type_ = type; }
  void set_note(uint8_t note) { this->note_ = note; }
  void set_channel(uint8_t channel) { this->channel_ = channel; }  // 0 = any

  /// Called by MidiComponent when connection state changes.
  void on_connection(bool connected) override {
    if (this->sensor_type_ == CONNECTION) {
      this->publish_state(connected);
    }
  }

  void handle_message(const MidiMessage &msg) override {
    if (this->sensor_type_ != NOTE) {
      return;
    }
    if (this->channel_ != 0 && msg.channel != this->channel_ - 1) {
      return;
    }
    if (msg.data1 != this->note_) {
      return;
    }
    if (msg.type == MidiMessageType::NOTE_ON) {
      // Note On with velocity 0 is equivalent to Note Off per MIDI spec.
      this->publish_state(msg.data2 > 0);
    } else if (msg.type == MidiMessageType::NOTE_OFF) {
      this->publish_state(false);
    }
  }

 protected:
  MidiBinarySensorType sensor_type_{CONNECTION};
  uint8_t note_{0};
  uint8_t channel_{0};  // 0 = any channel
};

}  // namespace esphome::midi
