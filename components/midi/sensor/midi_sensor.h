#pragma once

#include "esphome/components/sensor/sensor.h"
#include "../midi_component.h"
#include "../publish_throttle.h"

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
      this->throttle_.submit(static_cast<float>(msg.data2));
    }
  }

  void set_publish_throttle(uint32_t interval_ms) override { this->throttle_.set_interval(interval_ms); }
  void loop_publish(uint32_t now_ms) override {
    float out;
    if (this->throttle_.tick(now_ms, out))
      this->publish_state(out);
  }

 protected:
  uint8_t cc_{0};
  uint8_t channel_{0};  // 0 = any channel
  PublishThrottle<float> throttle_;
};

}  // namespace esphome::midi
