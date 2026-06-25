#pragma once

#include "esphome/components/sensor/sensor.h"
#include "../midi_component.h"

namespace esphome::midi {

/// ESPHome sensor that publishes the value of a MIDI Control Change message.
///
/// Registered with MidiComponent via register_sensor(). The parent calls
/// handle_message() for every parsed message; this sensor filters by CC number.
class MidiSensor : public sensor::Sensor, public MidiMessageListener {
 public:
  void set_control_change(uint8_t cc) { this->cc_ = cc; }
  void set_channel(uint8_t channel) { this->channel_ = channel; }  // 0 = any

  void handle_message(const MidiMessage &msg) override {
    if (msg.type == MidiMessageType::CONTROL_CHANGE && msg.data1 == this->cc_ &&
        (this->channel_ == 0 || msg.channel == this->channel_ - 1)) {
      this->publish_state(msg.data2);
    }
  }

 protected:
  uint8_t cc_{0};
  uint8_t channel_{0};  // 0 = any channel
};

}  // namespace esphome::midi
