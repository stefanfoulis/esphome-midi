#include "midi_number.h"
#include "../midi_component.h"

#include "esphome/core/defines.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

#ifdef USE_API
#include "esphome/components/api/api_server.h"
#endif

namespace esphome::midi {

static const char *const TAG = "midi.number";

void MidiNumber::control(float value) {
  // A write from HA (UI drag / automation / number.set). Move the surface to
  // match and, when syncing, treat it as a surface-originated command so the
  // followed entity is driven too. (Engine follow-writes go through
  // apply_surface_(), which never calls control(), so there is no loop.)
  const uint8_t midi = this->to_midi_(value);
  if (this->parent_ != nullptr) {
    this->parent_->send_control_change(this->channel_, this->cc_, midi);
  }
  this->publish_state(value);
  if (this->has_sync_) {
    this->engine_.notify_device(value, millis());
  }
}

void MidiNumber::apply_surface_(float source_value) {
  // Engine-driven follow-write: drive the motor/LED ring to the entity's value
  // and reflect it as the number's state. Deliberately does NOT notify the
  // engine (this is not a surface-originated change), avoiding a command echo.
  if (this->parent_ != nullptr) {
    this->parent_->send_control_change(this->channel_, this->cc_, this->to_midi_(source_value));
  }
  this->publish_state(source_value);
}

void MidiNumber::service_sync_(uint32_t now_ms) {
  SyncEngine::Action action;
  if (!this->engine_.poll(now_ms, action))
    return;
  if (action.command)
    this->send_light_command_(action.command_target);
  if (action.apply)
    this->apply_surface_(action.apply_source);
}

void MidiNumber::send_light_command_(float target_value) {
#ifdef USE_API_HOMEASSISTANT_SERVICES
  // target_value is in the entity attribute domain (e.g. brightness 0..255).
  const int target = static_cast<int>(target_value + 0.5f);
  api::HomeassistantActionRequest req;
  std::string service;
  // Keep all string storage alive until send completes (StringRef is a view).
  std::string entity = this->sync_entity_;
  std::string attr = this->sync_attr_;
  std::string value_str;
  if (target <= 0) {
    service = "light.turn_off";
    req.service = StringRef(service);
    req.data.init(2);
    auto &kv_e = req.data.emplace_back();
    kv_e.key = StringRef("entity_id");
    kv_e.value = StringRef(entity);
    auto &kv_t = req.data.emplace_back();
    kv_t.key = StringRef("transition");
    kv_t.value = StringRef("0");
    api::global_api_server->send_homeassistant_action(req);
  } else {
    service = "light.turn_on";
    value_str = to_string(target);
    req.service = StringRef(service);
    req.data.init(3);
    auto &kv_e = req.data.emplace_back();
    kv_e.key = StringRef("entity_id");
    kv_e.value = StringRef(entity);
    auto &kv_a = req.data.emplace_back();
    kv_a.key = StringRef(attr);
    kv_a.value = StringRef(value_str);
    auto &kv_t = req.data.emplace_back();
    kv_t.key = StringRef("transition");
    kv_t.value = StringRef("0");
    api::global_api_server->send_homeassistant_action(req);
  }
#else
  ESP_LOGW(TAG, "sync command requires api: homeassistant_services");
#endif
}

void MidiNumber::on_follow_state_(const std::string &state) {
  if (state == "on") {
    this->follow_on_ = true;
    this->have_follow_state_ = true;
  } else if (state == "off") {
    this->follow_on_ = false;
    this->have_follow_state_ = true;
  } else {
    // unknown / unavailable: don't drive the surface from a bogus state.
    return;
  }
  this->recompute_follow_();
}

void MidiNumber::on_follow_attribute_(const std::string &value) {
  auto parsed = parse_number<float>(value);
  if (parsed.has_value()) {
    this->follow_attr_ = *parsed;
    this->have_follow_attr_ = true;
  } else {
    // Attribute absent (e.g. brightness is null while the light is off).
    this->have_follow_attr_ = false;
  }
  this->recompute_follow_();
}

void MidiNumber::recompute_follow_() {
  if (!this->have_follow_state_)
    return;
  float target;
  if (!this->follow_on_) {
    target = this->target_min_;  // off -> bottom of the range (CC 0)
  } else if (this->have_follow_attr_) {
    target = this->follow_attr_;
  } else {
    // On but attribute not yet known: wait for it rather than snapping to 0.
    return;
  }
  this->engine_.notify_follow(target);
}

void MidiNumber::setup_sync() {
  if (!this->has_sync_)
    return;
#ifdef USE_API_HOMEASSISTANT_STATES
  // Bare entity state (on/off) — pass nullopt attribute (an empty string would
  // subscribe to an empty-named attribute, not the state).
  api::global_api_server->subscribe_home_assistant_state(
      this->sync_entity_, optional<std::string>(),
      [this](StringRef state) { this->on_follow_state_(state.str()); });
  // The followed attribute (e.g. brightness).
  api::global_api_server->subscribe_home_assistant_state(
      this->sync_entity_, optional<std::string>(this->sync_attr_),
      [this](StringRef value) { this->on_follow_attribute_(value.str()); });
  ESP_LOGCONFIG(TAG, "  Sync: following '%s' (%s)", this->sync_entity_.c_str(), this->sync_attr_.c_str());
#else
  ESP_LOGW(TAG, "sync requires api: homeassistant_states");
#endif
}

}  // namespace esphome::midi
