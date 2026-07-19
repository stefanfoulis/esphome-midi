#include "midi_switch.h"
#include "../midi_component.h"
#include "../ha_actions.h"

#include "esphome/core/defines.h"
#include "esphome/core/log.h"

#ifdef USE_API
#include "esphome/components/api/api_server.h"
#endif

namespace esphome::midi {

static const char *const TAG = "midi.switch";

void MidiSwitch::write_state(bool state) {
  // A write from HA (UI toggle / automation). Drive the LED + state, and when
  // bound to a light, command it too (the switch entity IS the button).
  if (this->parent_ != nullptr) {
    this->parent_->send_control_change(this->channel_, this->cc_, state ? 127 : 0);
  }
  this->publish_state(state);
  if (this->has_sync_)
    this->command_light_(state);
}

void MidiSwitch::command_light_(bool on) {
#ifdef USE_API_HOMEASSISTANT_SERVICES
  ha_light_on_off(this->sync_entity_, on);
#else
  ESP_LOGW(TAG, "sync command requires api: homeassistant_services");
#endif
}

void MidiSwitch::on_follow_state_(const std::string &state) {
  bool on;
  if (state == "on") {
    on = true;
  } else if (state == "off") {
    on = false;
  } else {
    return;  // unknown / unavailable: leave the LED alone
  }
  if (this->follow_synced_ && this->state == on)
    return;  // already aligned — skip the redundant LED write
  this->follow_synced_ = true;
  // Follow-write: LED + state only, never a command (no loop; the BCF sets its
  // internal toggle state from the incoming CC and does not echo it).
  if (this->parent_ != nullptr) {
    this->parent_->send_control_change(this->channel_, this->cc_, on ? 127 : 0);
  }
  this->publish_state(on);
}

void MidiSwitch::setup_sync() {
  if (!this->has_sync_)
    return;
#ifdef USE_API_HOMEASSISTANT_STATES
  api::global_api_server->subscribe_home_assistant_state(
      this->sync_entity_, optional<std::string>(),
      [this](StringRef state) { this->on_follow_state_(state.str()); });
  ESP_LOGCONFIG(TAG, "  Sync: following '%s'", this->sync_entity_.c_str());
#else
  ESP_LOGW(TAG, "sync requires api: homeassistant_states");
#endif
}

}  // namespace esphome::midi
