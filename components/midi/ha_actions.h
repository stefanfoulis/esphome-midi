#pragma once

#include <cstdio>
#include <string>
#include "esphome/core/defines.h"

#ifdef USE_API
#include "esphome/components/api/api_server.h"
#endif

namespace esphome {
namespace midi {

/// Minimal Home Assistant service calls used by the sync feature (lights +
/// media players). StringRef is a view; every referenced string lives on the
/// caller's stack until send_homeassistant_action returns (it serializes
/// synchronously).

#ifdef USE_API_HOMEASSISTANT_SERVICES

/// media_player.volume_set with volume_level as a 0..1 float.
inline void ha_media_volume_set(const std::string &entity, float volume) {
  if (volume < 0.0f)
    volume = 0.0f;
  if (volume > 1.0f)
    volume = 1.0f;
  char buf[8];
  snprintf(buf, sizeof(buf), "%.3f", volume);
  api::HomeassistantActionRequest req;
  req.service = StringRef("media_player.volume_set");
  req.data.init(2);
  auto &kv_e = req.data.emplace_back();
  kv_e.key = StringRef("entity_id");
  kv_e.value = StringRef(entity);
  auto &kv_v = req.data.emplace_back();
  kv_v.key = StringRef("volume_level");
  kv_v.value = StringRef(buf);
  api::global_api_server->send_homeassistant_action(req);
}

/// light.turn_on with one numeric attribute (brightness / color_temp_kelvin…),
/// transition 0 so a live command stream tracks the surface without fades.
inline void ha_light_set_attr(const std::string &entity, const std::string &attr, int value) {
  api::HomeassistantActionRequest req;
  const std::string value_str = to_string(value);
  req.service = StringRef("light.turn_on");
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

/// light.turn_off, transition 0 (snap — same as the retired automations).
inline void ha_light_turn_off(const std::string &entity) {
  api::HomeassistantActionRequest req;
  req.service = StringRef("light.turn_off");
  req.data.init(2);
  auto &kv_e = req.data.emplace_back();
  kv_e.key = StringRef("entity_id");
  kv_e.value = StringRef(entity);
  auto &kv_t = req.data.emplace_back();
  kv_t.key = StringRef("transition");
  kv_t.value = StringRef("0");
  api::global_api_server->send_homeassistant_action(req);
}

/// light.turn_on / light.turn_off without extra data (button toggles — let the
/// light use its own default transition).
inline void ha_light_on_off(const std::string &entity, bool on) {
  api::HomeassistantActionRequest req;
  req.service = on ? StringRef("light.turn_on") : StringRef("light.turn_off");
  req.data.init(1);
  auto &kv_e = req.data.emplace_back();
  kv_e.key = StringRef("entity_id");
  kv_e.value = StringRef(entity);
  api::global_api_server->send_homeassistant_action(req);
}

/// media_player.join: make `member` follow `leader`'s group/stream. HA's
/// group_members schema ensure_list-wraps a plain string, so no list syntax
/// is needed.
inline void ha_media_join(const std::string &leader, const std::string &member) {
  api::HomeassistantActionRequest req;
  req.service = StringRef("media_player.join");
  req.data.init(2);
  auto &kv_e = req.data.emplace_back();
  kv_e.key = StringRef("entity_id");
  kv_e.value = StringRef(leader);
  auto &kv_m = req.data.emplace_back();
  kv_m.key = StringRef("group_members");
  kv_m.value = StringRef(member);
  api::global_api_server->send_homeassistant_action(req);
}

/// media_player.unjoin: detach `member` from whatever group it is in.
inline void ha_media_unjoin(const std::string &member) {
  api::HomeassistantActionRequest req;
  req.service = StringRef("media_player.unjoin");
  req.data.init(1);
  auto &kv_e = req.data.emplace_back();
  kv_e.key = StringRef("entity_id");
  kv_e.value = StringRef(member);
  api::global_api_server->send_homeassistant_action(req);
}

/// media_player.media_play: resume a paused player/group.
inline void ha_media_play(const std::string &entity) {
  api::HomeassistantActionRequest req;
  req.service = StringRef("media_player.media_play");
  req.data.init(1);
  auto &kv_e = req.data.emplace_back();
  kv_e.key = StringRef("entity_id");
  kv_e.value = StringRef(entity);
  api::global_api_server->send_homeassistant_action(req);
}

/// media_player.media_pause: pause a playing player/group.
inline void ha_media_pause(const std::string &entity) {
  api::HomeassistantActionRequest req;
  req.service = StringRef("media_player.media_pause");
  req.data.init(1);
  auto &kv_e = req.data.emplace_back();
  kv_e.key = StringRef("entity_id");
  kv_e.value = StringRef(entity);
  api::global_api_server->send_homeassistant_action(req);
}

#endif  // USE_API_HOMEASSISTANT_SERVICES

}  // namespace midi
}  // namespace esphome
