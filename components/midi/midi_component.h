#pragma once

#include "esphome/core/component.h"
#include "esphome/components/uart/uart.h"
#include "midi_parser.h"

namespace esphome::midi {

class MidiComponent : public Component, public uart::UARTDevice {
 public:
  void setup() override;
  void loop() override;
  void dump_config() override;

  float get_setup_priority() const override { return setup_priority::DATA; }

 protected:
  MidiParser parser_;
};

}  // namespace esphome::midi
