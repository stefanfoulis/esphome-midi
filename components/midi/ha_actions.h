#pragma once

#include <cstdio>
#include <string>
#include "esphome/core/defines.h"

#ifdef USE_API
#include "esphome/components/api/api_server.h"
#endif
#ifdef USE_API_HOMEASSISTANT_ACTION_RESPONSES
#include "esphome/core/hal.h"
#include "esphome/core/version.h"
// api_server.h only forward-declares ActionResponse; its definition (used
// below for is_success()/get_error_message()) lives here.
#include "esphome/components/api/homeassistant_service.h"
#include "action_check.h"
#endif

namespace esphome {
namespace midi {

/// Minimal Home Assistant service calls used by the sync feature (lights +
/// media players). The request fields are views; every referenced string lives
/// on the caller's stack until send_homeassistant_action returns (it
/// serializes synchronously).

#ifdef USE_API_HOMEASSISTANT_SERVICES

/// The request's service, key and value fields are ProgmemStringRef (ESPHome
/// 2026.11+). The strings here are in RAM, which ProgmemStringRef accepts too.
inline ProgmemStringRef ha_str(const char *s) { return ProgmemStringRef(StringRef(s)); }
inline ProgmemStringRef ha_str(const std::string &s) { return ProgmemStringRef(StringRef(s)); }

#ifdef USE_API_HOMEASSISTANT_ACTION_RESPONSES
/// One process-wide instance: the device has a single HA connection, so one
/// verdict covers every sync entity's actions.
inline ActionCheck &ha_action_check() {
  static ActionCheck instance;
  return instance;
}

/// Logs a failed action response: HA executed the service call and the call
/// itself failed (e.g. an unknown entity_id). That is a config problem, not
/// the "actions blocked" condition ActionCheck tracks, so it is logged here
/// rather than folded into that verdict. Rate-limited so a sync entity
/// retrying the same bad entity_id on every command_throttle tick can't
/// flood the log.
inline void log_ha_action_failure_(const StringRef &error) {
  static uint32_t last_log_ms = 0;
  const uint32_t now = millis();
  if (last_log_ms != 0 && now - last_log_ms < 10000)
    return;
  last_log_ms = now;
  ESP_LOGW("midi", "Home Assistant action failed: %s", error.c_str());
}
#endif  // USE_API_HOMEASSISTANT_ACTION_RESPONSES

/// Every ha_* function below sends its request through here instead of
/// calling send_homeassistant_action directly, so at most one request at a
/// time carries a call_id: ActionCheck (action_check.h) decides when a
/// confirmation is actually needed; this just wires that decision to
/// call_id/response plumbing ESPHome provides.
///
/// ESPHome 2026.12 changed that plumbing: send_homeassistant_action started
/// reporting whether a client actually took the request, and
/// register_action_response_callback takes that outcome so the server can
/// auto-fail an unsent call with "Not sent" instead of waiting forever for a
/// response that can never arrive. Both shapes are supported here since HA
/// itself (the thing ActionCheck probes) pairs with the newer one. A "Not
/// sent" call never reached a client at all, so it is routed to
/// ActionCheck::on_not_sent (no verdict) rather than treated as a response.
/// So is a callback the server itself fails with "Disconnected" (the client
/// went away before HA answered) — same handling, same reason: ESPHome's own
/// API layer spoke, not HA, so it proves nothing about the option.
inline void send_ha_action_(api::HomeassistantActionRequest &req) {
#ifdef USE_API_HOMEASSISTANT_ACTION_RESPONSES
  const uint32_t now = millis();
  // is_connected(true) = at least one client with a state subscription: only
  // HA (or an equivalent client) ever has one, so a plain `esphome logs`
  // viewer neither starts the settle window nor justifies a check.
  if (ha_action_check().want_check(now, api::global_api_server->is_connected(true))) {
    // Starts well clear of ESPHome's own homeassistant.action call_id counter
    // (which starts at 1), so the two id spaces never collide on the wire.
    static uint32_t next_call_id = 0x4D000000;
    const uint32_t call_id = next_call_id++;
    req.call_id = call_id;
    ha_action_check().on_sent(call_id, now);
    auto callback = [call_id](const api::ActionResponse &response) {
      // ESPHome's own API layer synthesizes these two exact failures — the
      // client disconnected, or (2026.12+) a call that was never actually
      // sent gets auto-failed by loop() — neither is HA's answer, so both
      // are routed like a not-sent request: no verdict, check available
      // again right away, and no bogus "action failed" log line.
      if (!response.is_success() && (response.get_error_message() == "Disconnected" ||
                                      response.get_error_message() == "Not sent")) {
        ha_action_check().on_not_sent(call_id);
        return;
      }
      ha_action_check().on_response(call_id, response.is_success());
      if (!response.is_success())
        log_ha_action_failure_(response.get_error_message());
    };
#if defined(ESPHOME_VERSION_CODE) && ESPHOME_VERSION_CODE >= VERSION_CODE(2026, 12, 0)
    const bool sent = api::global_api_server->send_homeassistant_action(req);
    if (sent) {
      api::global_api_server->register_action_response_callback(call_id, true, callback);
    } else {
      // No client took the request — nothing was learned, not even a
      // non-response. Give the check back for the next opportunity instead
      // of registering a callback for a reply that will never come.
      ha_action_check().on_not_sent(call_id);
    }
    return;
#else
    api::global_api_server->register_action_response_callback(call_id, callback);
#endif
  }
#endif  // USE_API_HOMEASSISTANT_ACTION_RESPONSES
  api::global_api_server->send_homeassistant_action(req);
}

/// media_player.volume_set with volume_level as a 0..1 float.
inline void ha_media_volume_set(const std::string &entity, float volume) {
  if (volume < 0.0f)
    volume = 0.0f;
  if (volume > 1.0f)
    volume = 1.0f;
  char buf[8];
  snprintf(buf, sizeof(buf), "%.3f", volume);
  api::HomeassistantActionRequest req;
  req.service = ha_str("media_player.volume_set");
  req.data.init(2);
  auto &kv_e = req.data.emplace_back();
  kv_e.key = ha_str("entity_id");
  kv_e.value = ha_str(entity);
  auto &kv_v = req.data.emplace_back();
  kv_v.key = ha_str("volume_level");
  kv_v.value = ha_str(buf);
  send_ha_action_(req);
}

/// light.turn_on with one numeric attribute (brightness / color_temp_kelvin…),
/// transition 0 so a live command stream tracks the surface without fades.
inline void ha_light_set_attr(const std::string &entity, const std::string &attr, int value) {
  api::HomeassistantActionRequest req;
  const std::string value_str = to_string(value);
  req.service = ha_str("light.turn_on");
  req.data.init(3);
  auto &kv_e = req.data.emplace_back();
  kv_e.key = ha_str("entity_id");
  kv_e.value = ha_str(entity);
  auto &kv_a = req.data.emplace_back();
  kv_a.key = ha_str(attr);
  kv_a.value = ha_str(value_str);
  auto &kv_t = req.data.emplace_back();
  kv_t.key = ha_str("transition");
  kv_t.value = ha_str("0");
  send_ha_action_(req);
}

/// light.turn_off, transition 0 (snap — same as the retired automations).
inline void ha_light_turn_off(const std::string &entity) {
  api::HomeassistantActionRequest req;
  req.service = ha_str("light.turn_off");
  req.data.init(2);
  auto &kv_e = req.data.emplace_back();
  kv_e.key = ha_str("entity_id");
  kv_e.value = ha_str(entity);
  auto &kv_t = req.data.emplace_back();
  kv_t.key = ha_str("transition");
  kv_t.value = ha_str("0");
  send_ha_action_(req);
}

/// light.turn_on / light.turn_off without extra data (button toggles — let the
/// light use its own default transition).
inline void ha_light_on_off(const std::string &entity, bool on) {
  api::HomeassistantActionRequest req;
  req.service = ha_str(on ? "light.turn_on" : "light.turn_off");
  req.data.init(1);
  auto &kv_e = req.data.emplace_back();
  kv_e.key = ha_str("entity_id");
  kv_e.value = ha_str(entity);
  send_ha_action_(req);
}

/// <domain>.select_option: pick one option of an input_select/select entity.
/// Both domains name the action the same way, so it is derived from the
/// entity_id rather than configured.
inline void ha_select_option(const std::string &entity, const std::string &option) {
  const std::string service = entity.substr(0, entity.find('.')) + ".select_option";
  api::HomeassistantActionRequest req;
  req.service = ha_str(service);
  req.data.init(2);
  auto &kv_e = req.data.emplace_back();
  kv_e.key = ha_str("entity_id");
  kv_e.value = ha_str(entity);
  auto &kv_o = req.data.emplace_back();
  kv_o.key = ha_str("option");
  kv_o.value = ha_str(option);
  send_ha_action_(req);
}

/// media_player.join: make `member` follow `leader`'s group/stream. HA's
/// group_members schema ensure_list-wraps a plain string, so no list syntax
/// is needed.
inline void ha_media_join(const std::string &leader, const std::string &member) {
  api::HomeassistantActionRequest req;
  req.service = ha_str("media_player.join");
  req.data.init(2);
  auto &kv_e = req.data.emplace_back();
  kv_e.key = ha_str("entity_id");
  kv_e.value = ha_str(leader);
  auto &kv_m = req.data.emplace_back();
  kv_m.key = ha_str("group_members");
  kv_m.value = ha_str(member);
  send_ha_action_(req);
}

/// media_player.unjoin: detach `member` from whatever group it is in.
inline void ha_media_unjoin(const std::string &member) {
  api::HomeassistantActionRequest req;
  req.service = ha_str("media_player.unjoin");
  req.data.init(1);
  auto &kv_e = req.data.emplace_back();
  kv_e.key = ha_str("entity_id");
  kv_e.value = ha_str(member);
  send_ha_action_(req);
}

/// media_player.media_play: resume a paused player/group.
inline void ha_media_play(const std::string &entity) {
  api::HomeassistantActionRequest req;
  req.service = ha_str("media_player.media_play");
  req.data.init(1);
  auto &kv_e = req.data.emplace_back();
  kv_e.key = ha_str("entity_id");
  kv_e.value = ha_str(entity);
  send_ha_action_(req);
}

/// media_player.media_pause: pause a playing player/group.
inline void ha_media_pause(const std::string &entity) {
  api::HomeassistantActionRequest req;
  req.service = ha_str("media_player.media_pause");
  req.data.init(1);
  auto &kv_e = req.data.emplace_back();
  kv_e.key = ha_str("entity_id");
  kv_e.value = ha_str(entity);
  send_ha_action_(req);
}

#endif  // USE_API_HOMEASSISTANT_SERVICES

}  // namespace midi
}  // namespace esphome
