#include "midi_component.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "ha_actions.h"
#include "midi_output.h"
#include "esphome/core/application.h"
#include "esphome/core/log.h"

namespace esphome::midi {

static const char *const TAG = "midi";

void MidiComponent::setup() {
  ESP_LOGCONFIG(TAG, "Setting up MIDI component...");
  this->last_active_sensing_ms_ = millis();
  for (auto *listener : this->message_listeners_) {
    listener->set_publish_throttle(this->publish_throttle_ms_);
    listener->setup_sync();
  }
}

void MidiComponent::loop() {
  const uint32_t now = millis();
  // Check active sensing timeout.
  if (this->active_sensing_timeout_ms_ > 0) {
    if (this->connected_ && (now - this->last_active_sensing_ms_) > this->active_sensing_timeout_ms_) {
      ESP_LOGD(TAG, "Active sensing timeout — marking disconnected");
      this->set_connected_(false);
    }
  }

  uint8_t byte;
  while (this->available()) {
    this->read_byte(&byte);
    if (this->parser_.parse_byte(byte)) {
      this->dispatch_(this->parser_.last_message());
    }
  }

  // Echo probe: skip entirely during a BCL suppress window — a probe sent
  // then would have its reply swallowed by the same suppression, so it would
  // never resolve until the window lifts anyway.
  if (!this->suppress_until_ms_ || now >= this->suppress_until_ms_) {
    uint8_t nonce;
    if (this->echo_probe_.poll(now, nonce)) {
      // Raw TX: the probe must reach the surface even while output is muted
      // by a prior echo detection — it is how we learn the echo has cleared.
      auto bytes = encode_control_change(EchoProbe::PROBE_CHANNEL - 1, EchoProbe::PROBE_CONTROLLER, nonce);
      this->write_array(bytes.data(), bytes.size());
    }
    if (this->echo_probe_.take_changed()) {
      const bool echo = this->echo_probe_.detected();
      // Resync only when leaving the muted state: the surface missed every
      // update while muted. The first clean result after boot needs none.
      const bool was_muted = this->echo_muted_;
      this->echo_muted_ = echo;
      if (echo) {
        ESP_LOGW(TAG,
                 "MIDI output is echoed back to the input: the surface merges MIDI IN into its "
                 "output. BCF2000/BCR2000: set global mode S-4 (EDIT+STORE, encoder 1, EXIT) and "
                 "connect MIDI OUT A. Output to the surface is muted until the echo stops.");
        this->status_set_warning("MIDI output echoed back to input");
      } else if (was_muted) {
        ESP_LOGI(TAG, "MIDI echo cleared — resuming output and resyncing the surface");
        this->update_status_warning_();
      }
      for (auto *listener : this->connection_listeners_)
        listener->on_echo(echo);
      if (was_muted && !echo)
        this->resync();
    }
  }

#ifdef USE_API_HOMEASSISTANT_ACTION_RESPONSES
  // Whether HA accepts this device's actions at all — independent of the
  // echo probe above, and only meaningful once a sync entity has sent one.
  // is_connected(true) = a client with a state subscription: a plain
  // `esphome logs` viewer does not have one, only HA (or an equivalent
  // client) does — the same definition ha_actions.h uses to decide when to
  // mark an action, so both sides of ActionCheck agree on "connected".
  ha_action_check().poll(now, api::global_api_server != nullptr && api::global_api_server->is_connected(true));
  if (ha_action_check().take_changed()) {
    const bool blocked = ha_action_check().blocked();
    if (blocked) {
      ESP_LOGW(TAG,
               "Home Assistant rejects this device's actions, so the surface cannot control HA. Enable: Settings → "
               "Devices & services → ESPHome → %s → Configure → 'Allow the device to perform Home Assistant "
               "actions'.",
               App.get_friendly_name().c_str());
    } else {
      ESP_LOGI(TAG, "Home Assistant now accepts this device's actions");
    }
    this->actions_blocked_ = blocked;
    if (blocked)
      this->status_set_warning("Home Assistant rejects this device's actions");
    else
      this->update_status_warning_();
    for (auto *listener : this->connection_listeners_)
      listener->on_actions_blocked(blocked);
  }
#endif  // USE_API_HOMEASSISTANT_ACTION_RESPONSES

  // Flush throttled (trailing/resting) publishes for every entity.
  for (auto *listener : this->message_listeners_)
    listener->loop_publish(now);
}

void MidiComponent::dump_config() {
  ESP_LOGCONFIG(TAG, "MIDI:");
  if (this->channel_ == 0) {
    ESP_LOGCONFIG(TAG, "  Channel: OMNI");
  } else {
    ESP_LOGCONFIG(TAG, "  Channel: %u", this->channel_);
  }
  if (this->active_sensing_timeout_ms_ > 0) {
    ESP_LOGCONFIG(TAG, "  Active sensing timeout: %ums", this->active_sensing_timeout_ms_);
  }
  ESP_LOGCONFIG(TAG, "  Echo probe: CC %u on channel %u, every %us clean / %us while echoed",
                EchoProbe::PROBE_CONTROLLER, EchoProbe::PROBE_CHANNEL,
                static_cast<unsigned>(EchoProbe::CLEAN_INTERVAL_MS / 1000),
                static_cast<unsigned>(EchoProbe::ECHO_INTERVAL_MS / 1000));
}

void MidiComponent::update_status_warning_() {
  // Each condition raises its own warning via status_set_warning() when it is
  // detected; this is the only path that clears it, and only once neither
  // condition still wants it set, so one cannot stomp on the other's warning.
  if (!this->echo_muted_ && !this->actions_blocked_)
    this->status_clear_warning();
}

void MidiComponent::write_midi_(const uint8_t *data, size_t len) {
  // All device-bound entity/BCL traffic funnels through here: while an echo
  // is detected, writing would only feed the loop that is flooding the HA
  // API, so every one of these sends is dropped until the probe clears.
  if (this->echo_probe_.detected())
    return;
  this->write_array(data, len);
}

void MidiComponent::send_control_change(uint8_t channel, uint8_t controller, uint8_t value) {
  auto bytes = encode_control_change(channel - 1, controller, value);
  this->write_midi_(bytes.data(), bytes.size());
}

void MidiComponent::send_note_on(uint8_t channel, uint8_t note, uint8_t velocity) {
  auto bytes = encode_note_on(channel - 1, note, velocity);
  this->write_midi_(bytes.data(), bytes.size());
}

void MidiComponent::send_note_off(uint8_t channel, uint8_t note, uint8_t velocity) {
  auto bytes = encode_note_off(channel - 1, note, velocity);
  this->write_midi_(bytes.data(), bytes.size());
}

void MidiComponent::send_program_change(uint8_t channel, uint8_t program) {
  auto bytes = encode_program_change(channel - 1, program);
  this->write_midi_(bytes.data(), bytes.size());
}

void MidiComponent::send_sysex(const std::vector<uint8_t> &data) {
  std::vector<uint8_t> frame;
  frame.reserve(data.size() + 2);
  frame.push_back(0xF0);
  frame.insert(frame.end(), data.begin(), data.end());
  frame.push_back(0xF7);
  this->write_midi_(frame.data(), frame.size());
}

static std::vector<uint8_t> bcl_frame(uint16_t idx, const char *text) {
  // F0 00 20 32 7F 14 20 iMSB iLSB <ascii> F7
  std::vector<uint8_t> b = {0x00, 0x20, 0x32, 0x7F, 0x14, 0x20,
                             (uint8_t)((idx >> 7) & 0x7F), (uint8_t)(idx & 0x7F)};
  for (const char *c = text; *c; c++)
    b.push_back((uint8_t)*c);
  return b;
}

void MidiComponent::send_bcl_preset() {
  if (this->echo_probe_.detected()) {
    ESP_LOGW(TAG, "Refusing to program the surface: output currently echoes back to the input");
    return;
  }

  // HA control layout — mirrors bcl_upload.py scheme_bcl().
  // Channel 1, one encoder group, faders motor-driven.
  static const char *lines[] = {
    "$rev F1", "$preset", "  .name 'HA Ctrl'", "  .snapshot off",
    "  .egroups 1", "  .init",
    // Faders 1-8 → CC 1-8, absolute, motor on
    "$fader 1", "  .easypar CC 1 1 0 127 absolute", "  .motor on",
    "$fader 2", "  .easypar CC 1 2 0 127 absolute", "  .motor on",
    "$fader 3", "  .easypar CC 1 3 0 127 absolute", "  .motor on",
    "$fader 4", "  .easypar CC 1 4 0 127 absolute", "  .motor on",
    "$fader 5", "  .easypar CC 1 5 0 127 absolute", "  .motor on",
    "$fader 6", "  .easypar CC 1 6 0 127 absolute", "  .motor on",
    "$fader 7", "  .easypar CC 1 7 0 127 absolute", "  .motor on",
    "$fader 8", "  .easypar CC 1 8 0 127 absolute", "  .motor on",
    // Encoders 1-8 → CC 11-18, absolute
    "$encoder 1", "  .easypar CC 1 11 0 127 absolute", "  .showvalue on", "  .mode bar/off",
    "$encoder 2", "  .easypar CC 1 12 0 127 absolute", "  .showvalue on", "  .mode bar/off",
    "$encoder 3", "  .easypar CC 1 13 0 127 absolute", "  .showvalue on", "  .mode bar/off",
    "$encoder 4", "  .easypar CC 1 14 0 127 absolute", "  .showvalue on", "  .mode bar/off",
    "$encoder 5", "  .easypar CC 1 15 0 127 absolute", "  .showvalue on", "  .mode bar/off",
    "$encoder 6", "  .easypar CC 1 16 0 127 absolute", "  .showvalue on", "  .mode bar/off",
    "$encoder 7", "  .easypar CC 1 17 0 127 absolute", "  .showvalue on", "  .mode bar/off",
    "$encoder 8", "  .easypar CC 1 18 0 127 absolute", "  .showvalue on", "  .mode bar/off",
    // Encoder pushes 1-8 → CC 51-58, toggleon
    "$button 1", "  .easypar CC 1 51 127 0 toggleon", "  .default 0",
    "$button 2", "  .easypar CC 1 52 127 0 toggleon", "  .default 0",
    "$button 3", "  .easypar CC 1 53 127 0 toggleon", "  .default 0",
    "$button 4", "  .easypar CC 1 54 127 0 toggleon", "  .default 0",
    "$button 5", "  .easypar CC 1 55 127 0 toggleon", "  .default 0",
    "$button 6", "  .easypar CC 1 56 127 0 toggleon", "  .default 0",
    "$button 7", "  .easypar CC 1 57 127 0 toggleon", "  .default 0",
    "$button 8", "  .easypar CC 1 58 127 0 toggleon", "  .default 0",
    // Button rows 1+2 (buttons 33-48) → CC 91-106
    "$button 33", "  .easypar CC 1 91 127 0 toggleon", "  .default 0",
    "$button 34", "  .easypar CC 1 92 127 0 toggleon", "  .default 0",
    "$button 35", "  .easypar CC 1 93 127 0 toggleon", "  .default 0",
    "$button 36", "  .easypar CC 1 94 127 0 toggleon", "  .default 0",
    "$button 37", "  .easypar CC 1 95 127 0 toggleon", "  .default 0",
    "$button 38", "  .easypar CC 1 96 127 0 toggleon", "  .default 0",
    "$button 39", "  .easypar CC 1 97 127 0 toggleon", "  .default 0",
    "$button 40", "  .easypar CC 1 98 127 0 toggleon", "  .default 0",
    "$button 41", "  .easypar CC 1 99 127 0 toggleon", "  .default 0",
    "$button 42", "  .easypar CC 1 100 127 0 toggleon", "  .default 0",
    "$button 43", "  .easypar CC 1 101 127 0 toggleon", "  .default 0",
    "$button 44", "  .easypar CC 1 102 127 0 toggleon", "  .default 0",
    "$button 45", "  .easypar CC 1 103 127 0 toggleon", "  .default 0",
    "$button 46", "  .easypar CC 1 104 127 0 toggleon", "  .default 0",
    "$button 47", "  .easypar CC 1 105 127 0 toggleon", "  .default 0",
    "$button 48", "  .easypar CC 1 106 127 0 toggleon", "  .default 0",
    // Bottom-right cluster (buttons 49-52) → CC 107-110
    "$button 49", "  .easypar CC 1 107 127 0 toggleon", "  .default 0",
    "$button 50", "  .easypar CC 1 108 127 0 toggleon", "  .default 0",
    "$button 51", "  .easypar CC 1 109 127 0 toggleon", "  .default 0",
    "$button 52", "  .easypar CC 1 110 127 0 toggleon", "  .default 0",
    // Freed ENCODER GROUPS keys (buttons 57-60) → CC 111-114
    "$button 57", "  .easypar CC 1 111 127 0 toggleon", "  .default 0",
    "$button 58", "  .easypar CC 1 112 127 0 toggleon", "  .default 0",
    "$button 59", "  .easypar CC 1 113 127 0 toggleon", "  .default 0",
    "$button 60", "  .easypar CC 1 114 127 0 toggleon", "  .default 0",
    // Everything above only edits the temporary preset, which the BCF2000
    // drops at power-off. Saving it as memory preset 1 makes it permanent:
    // the BCF starts on the preset that was active at switch-off (.startup
    // defaults to "last"), so it must be on P-1 when switched off.
    "$store 1",
    "$end",
    nullptr,
  };
  // Count lines
  uint16_t n = 0;
  while (lines[n] != nullptr) n++;

  ESP_LOGI("midi", "Sending BCL preset to BCF2000 (%u lines)...", n);

  // Suppress incoming dispatch for the duration of the send + 2s for .init flood.
  this->suppress_incoming_ms(n * 25 + 2000);

  // Run in a FreeRTOS task so the main loop (WiFi, API, watchdog) stays alive
  // during the ~3.5s blocking send. We capture `this` and the static `lines`
  // pointer — both outlive the task.
  struct Args { MidiComponent *self; const char **lines; uint16_t n; };
  auto *args = new Args{this, lines, n};

  xTaskCreate([](void *pv) {
    auto *a = static_cast<Args *>(pv);
    for (uint16_t i = 0; i < a->n; i++) {
      a->self->send_sysex(bcl_frame(i, a->lines[i]));
      vTaskDelay(pdMS_TO_TICKS(25));  // 25ms between frames, yields to scheduler
    }
    ESP_LOGI("midi", "BCL preset sent (%u lines)", a->n);
    delete a;
    vTaskDelete(nullptr);
  }, "bcl_upload", 4096, args, 0, nullptr);
}

void MidiComponent::resync() {
  // Re-emit every output entity's current value; input-only listeners no-op.
  for (auto *listener : this->message_listeners_) {
    listener->resend_state();
  }
}

bool MidiComponent::channel_matches_(uint8_t msg_channel) const {
  // channel_ 0 = OMNI; msg_channel is 0-indexed.
  return this->channel_ == 0 || msg_channel == this->channel_ - 1;
}

void MidiComponent::set_connected_(bool connected) {
  if (this->connected_ == connected) {
    return;
  }
  this->connected_ = connected;
  for (auto *listener : this->connection_listeners_) {
    listener->on_connection(connected);
  }
}

void MidiComponent::dispatch_(const MidiMessage &msg) {
  // Suppress incoming messages for a window after BCL send to absorb .init flood.
  if (this->suppress_until_ms_ && millis() < this->suppress_until_ms_)
    return;

  // Active sensing — update connection state regardless of channel filter.
  if (msg.type == MidiMessageType::ACTIVE_SENSING) {
    this->last_active_sensing_ms_ = millis();
    if (!this->connected_) {
      ESP_LOGD(TAG, "Active sensing received — marking connected");
      this->set_connected_(true);
    }
    return;
  }

  // System real-time (clock, start, stop, continue, reset) — no channel.
  if (static_cast<uint8_t>(msg.type) >= 0xF8) {
    return;  // ignore other real-time for now
  }

  // Echo probe: CC(channel 16, controller 119) round-trips are our own probe
  // traffic reflected back by the surface, never a user interaction — consume
  // unconditionally before the channel filter so they never reach an entity.
  if (this->echo_probe_.on_message(msg, millis()))
    return;

  // Channel filter.
  if (!this->channel_matches_(msg.channel)) {
    ESP_LOGD(TAG, "Dropping msg type=0x%02X ch=%u (filter ch=%u)",
             static_cast<uint8_t>(msg.type), msg.channel + 1, this->channel_);
    return;
  }

  ESP_LOGD(TAG, "MIDI msg: type=0x%02X ch=%u d1=%u d2=%u",
           static_cast<uint8_t>(msg.type), msg.channel + 1, msg.data1, msg.data2);

  for (auto *listener : this->message_listeners_) {
    listener->handle_message(msg);
  }
}

}  // namespace esphome::midi
