#include "midi_component.h"
#include "esphome/core/log.h"

namespace esphome::midi {

static const char *const TAG = "midi";

void MidiComponent::setup() {
  ESP_LOGCONFIG(TAG, "Setting up MIDI component...");
}

void MidiComponent::loop() {
  uint8_t byte;
  while (this->available()) {
    this->read_byte(&byte);
    this->parser_.parse_byte(byte);
  }
}

void MidiComponent::dump_config() {
  ESP_LOGCONFIG(TAG, "MIDI:");
  this->check_uart_settings(31250);
}

}  // namespace esphome::midi
