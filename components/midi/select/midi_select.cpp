#include "midi_select.h"

#include "esphome/core/log.h"

namespace esphome::midi {

static const char *const TAG = "midi.select";

void MidiSelect::setup() {
  if (this->type_ != MidiSelectType::STARTUP_PRESET)
    return;  // the active preset has no state until the surface announces one

  // Option index and startup preset are the same number: option 0 is "last
  // used" (STARTUP_PRESET_LAST), option i is memory preset i.
  this->pref_ = this->make_entity_preference<size_t>();
  size_t index = STARTUP_PRESET_LAST;
  if (!this->pref_.load(&index) || !this->has_index(index))
    index = STARTUP_PRESET_LAST;
  // Adopted, not sent: the surface kept this setting while this device was
  // rebooting, and writing it back would cost an upload for nothing.
  this->parent_->restore_startup_preset(static_cast<uint8_t>(index));
  this->publish_state(index);
}

void MidiSelect::dump_config() {
  LOG_SELECT("", "MIDI Select", this);
  ESP_LOGCONFIG(TAG, "  Type: %s",
                this->type_ == MidiSelectType::ACTIVE_PRESET ? "active_preset" : "startup_preset");
}

void MidiSelect::control(size_t index) {
  if (this->type_ == MidiSelectType::ACTIVE_PRESET) {
    // No publish_state(): the surface announces the preset it ends up on, and
    // that announcement is this entity's only source of state.
    this->parent_->select_preset(static_cast<uint8_t>(index + 1));
    return;
  }
  this->parent_->set_startup_preset(static_cast<uint8_t>(index));
  this->publish_state(index);
  this->pref_.save(&index);
}

void MidiSelect::on_preset_selected(uint8_t preset) {
  if (this->type_ != MidiSelectType::ACTIVE_PRESET)
    return;
  const size_t index = preset - 1;
  if (!this->has_index(index)) {
    ESP_LOGW(TAG, "Surface is on memory preset %u, which has no option here", preset);
    return;
  }
  this->publish_state(index);
}

}  // namespace esphome::midi
