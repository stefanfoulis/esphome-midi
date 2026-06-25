#pragma once

#include <vector>

#include "esphome/core/component.h"
#include "esphome/components/uart/uart.h"
#include "midi_parser.h"

namespace esphome::midi {

// Forward declarations — full definitions pulled into midi_component.cpp.
class MidiSensor;
class MidiBinarySensor;

class MidiComponent : public Component, public uart::UARTDevice {
 public:
  void setup() override;
  void loop() override;
  void dump_config() override;

  float get_setup_priority() const override { return setup_priority::DATA; }

  // Configuration setters (called from Python-generated code).

  /// channel: 0 = OMNI (all channels), 1–16 = specific MIDI channel.
  void set_channel(uint8_t channel) { this->channel_ = channel; }

  /// active_sensing_timeout_ms: 0 = disabled; otherwise mark disconnected
  /// when no 0xFE byte arrives within this window.
  void set_active_sensing_timeout(uint32_t ms) { this->active_sensing_timeout_ms_ = ms; }

  // Sub-entity registration.
  void register_sensor(MidiSensor *sensor);
  void register_binary_sensor(MidiBinarySensor *binary_sensor);

 protected:
  void dispatch_(const MidiMessage &msg);
  void set_connected_(bool connected);
  bool channel_matches_(uint8_t msg_channel) const;

  MidiParser parser_;

  uint8_t channel_{0};               // 0 = OMNI
  uint32_t active_sensing_timeout_ms_{0};
  uint32_t last_active_sensing_ms_{0};
  bool connected_{false};

  std::vector<MidiSensor *> sensors_;
  std::vector<MidiBinarySensor *> binary_sensors_;
};

}  // namespace esphome::midi
