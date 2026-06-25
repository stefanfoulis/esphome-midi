#include "midi_switch.h"
#include "../midi_component.h"

namespace esphome::midi {

void MidiSwitch::write_state(bool state) {
  if (this->parent_ != nullptr) {
    this->parent_->send_control_change(this->channel_, this->cc_, state ? 127 : 0);
  }
  this->publish_state(state);
}

}  // namespace esphome::midi
