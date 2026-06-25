#pragma once

#include "esphome/components/sensor/sensor.h"
#include "../midi_parser.h"

namespace esphome::midi {

/// ESPHome sensor that publishes the value of a MIDI Control Change message.
///
/// Registered with MidiComponent via register_sensor(). The parent calls
/// handle_message() for every parsed message; this sensor filters by CC number.
class MidiSensor : public sensor::Sensor {
 public:
  void set_control_change(uint8_t cc) { this->cc_ = cc; }

  void handle_message(const MidiMessage &msg) {
    if (msg.type == MidiMessageType::CONTROL_CHANGE && msg.data1 == this->cc_) {
      this->publish_state(msg.data2);
    }
  }

 protected:
  uint8_t cc_{0};
};

}  // namespace esphome::midi
