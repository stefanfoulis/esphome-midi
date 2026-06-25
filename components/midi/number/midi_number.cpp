#include "midi_number.h"
#include "../midi_component.h"

namespace esphome::midi {

void MidiNumber::control(float value) {
  const uint8_t midi = this->to_midi_(value);
  if (this->parent_ != nullptr) {
    this->parent_->send_control_change(this->channel_, this->cc_, midi);
  }
  this->publish_state(value);
}

}  // namespace esphome::midi
