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
  // A finished BCL chain, once its suppression window has lifted: free the
  // lines, let the next chain through, and settle what the chain changed.
  if (this->bcl_sent_.load() && (!this->suppress_until_ms_ || now >= this->suppress_until_ms_)) {
    this->bcl_sent_.store(false);
    this->bcl_sending_.store(false);
    std::vector<std::string>().swap(this->bcl_lines_);
    if (this->bcl_adopt_preset_ != 0) {
      // A full upload swallows its own closing recall's announcement (input
      // is suppressed for the whole send), so the chain declares the preset
      // it left the surface on.
      const uint8_t preset = this->bcl_adopt_preset_;
      this->bcl_adopt_preset_ = 0;
      this->note_preset_selected_(preset);
    } else if (this->resync_pending_) {
      this->resync_pending_ = false;
      this->resync();
    }
  }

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
  ESP_LOGCONFIG(TAG, "  Preset announcement: CC %u on channel %u", PRESET_ANNOUNCE_CC, PRESET_ANNOUNCE_CHANNEL);
  ESP_LOGCONFIG(TAG, "  Startup preset: %s", bcl_startup_argument(this->startup_preset_).c_str());
  if (this->active_preset_ != 0) {
    ESP_LOGCONFIG(TAG, "  Active preset: %u", this->active_preset_);
  } else {
    ESP_LOGCONFIG(TAG, "  Active preset: not announced yet");
  }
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

// Pacing between BCL lines: the surface acknowledges each one, and crowding
// them makes it drop lines.
static const uint32_t BCL_LINE_INTERVAL_MS = 25;

bool MidiComponent::send_bcl_chain_(std::vector<std::string> &&lines, const char *what, uint32_t suppress_ms,
                                    uint8_t adopt_preset) {
  if (this->echo_probe_.detected()) {
    ESP_LOGW(TAG, "Refusing to %s: output currently echoes back to the input", what);
    return false;
  }
  if (this->bcl_sending_.load()) {
    // Refused rather than queued: a chain is the surface's whole state, and a
    // second one landing mid-send would race the first for the same presets.
    ESP_LOGW(TAG, "Refusing to %s: the surface is still being programmed", what);
    return false;
  }

  this->bcl_lines_ = std::move(lines);
  this->bcl_adopt_preset_ = adopt_preset;
  this->bcl_sending_.store(true);
  if (suppress_ms != 0)
    this->suppress_incoming_ms(suppress_ms);

  // Run in a FreeRTOS task so the main loop (WiFi, API, watchdog) stays alive
  // during the blocking send — a full upload takes several seconds. The task
  // only reads `bcl_lines_`, which the loop frees once `bcl_sent_` is set.
  const BaseType_t started = xTaskCreate(
      [](void *pv) {
        auto *self = static_cast<MidiComponent *>(pv);
        const size_t n = self->bcl_lines_.size();
        for (size_t i = 0; i < n; i++) {
          self->send_sysex(bcl_frame(static_cast<uint16_t>(i), self->bcl_lines_[i]));
          vTaskDelay(pdMS_TO_TICKS(BCL_LINE_INTERVAL_MS));  // yields to the scheduler
        }
        ESP_LOGI(TAG, "BCL chain sent (%u lines)", static_cast<unsigned>(n));
        self->bcl_sent_.store(true);
        vTaskDelete(nullptr);
      },
      "bcl_upload", 4096, this, 0, nullptr);
  if (started != pdPASS) {
    // Nothing will ever set bcl_sent_, so undo the handover here instead of
    // leaving the surface locked out of every future chain.
    ESP_LOGE(TAG, "Failed to %s: no memory for the upload task", what);
    this->bcl_sending_.store(false);
    this->bcl_adopt_preset_ = 0;
    this->suppress_until_ms_ = 0;
    std::vector<std::string>().swap(this->bcl_lines_);
    return false;
  }
  return true;
}

void MidiComponent::send_bcl_preset() {
  auto lines = bcl_layout_lines(this->startup_preset_);
  const uint16_t n = static_cast<uint16_t>(lines.size());
  const uint8_t recalled = bcl_recall_preset(this->startup_preset_);
  ESP_LOGI(TAG, "Programming the surface: %u BCL lines, presets 1-2, startup %s, ending on preset %u", n,
           bcl_startup_argument(this->startup_preset_).c_str(), recalled);
  // Input stays suppressed for the whole send plus the .init flood that
  // follows it — which also swallows the closing recall's announcement, hence
  // `recalled` as the adopt preset.
  this->send_bcl_chain_(std::move(lines), "program the surface", n * BCL_LINE_INTERVAL_MS + 2000, recalled);
}

void MidiComponent::select_preset(uint8_t preset) {
  if (preset < 1 || preset > MAX_MEMORY_PRESET) {
    ESP_LOGW(TAG, "Ignoring preset %u: the surface has memory presets 1-%u", preset, MAX_MEMORY_PRESET);
    return;
  }
  ESP_LOGI(TAG, "Selecting memory preset %u", preset);
  // No suppression: a recall of a preset with `.snapshot off` produces just
  // that preset's announcement, and hearing it is what confirms the switch.
  this->send_bcl_chain_(bcl_recall_lines(preset), "select a preset", 0, 0);
}

void MidiComponent::set_startup_preset(uint8_t preset) {
  if (preset > MAX_MEMORY_PRESET) {
    ESP_LOGW(TAG, "Ignoring startup preset %u: the surface has memory presets 1-%u (0 = last used)", preset,
             MAX_MEMORY_PRESET);
    return;
  }
  this->startup_preset_ = preset;
  const std::string argument = bcl_startup_argument(preset);
  if (!this->connected_) {
    // Every full upload carries `.startup`, so the value is not lost — it
    // just reaches the surface the next time one runs.
    ESP_LOGI(TAG, "Startup preset %s stored; the surface is not connected, it is written with the next upload",
             argument.c_str());
    return;
  }
  ESP_LOGI(TAG, "Setting the surface's startup preset to %s", argument.c_str());
  this->send_bcl_chain_(bcl_startup_lines(preset), "set the startup preset", 0, 0);
}

void MidiComponent::note_preset_selected_(uint8_t preset) {
  this->active_preset_ = preset;
  ESP_LOGI(TAG, "Surface is on memory preset %u", preset);
  for (auto *listener : this->preset_listeners_)
    listener->on_preset_selected(preset);
  // A memory preset holds no element values, so the new layout's faders and
  // LEDs still show the previous preset's positions: push Home Assistant's
  // current state back over them.
  if (this->bcl_sending_.load()) {
    this->resync_pending_ = true;  // the upload task owns the UART right now
  } else {
    this->resync();
  }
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

  // Preset announcement: every memory preset's LEARN output sends CC 118 on
  // channel 16 carrying its own number whenever that preset is selected — by
  // the PRESET buttons, a Program Change or one of our recalls. Ours, never a
  // user interaction: consume it before the channel filter so it can never
  // reach an entity.
  if (msg.type == MidiMessageType::CONTROL_CHANGE && is_preset_announcement(msg.channel, msg.data1)) {
    const uint8_t preset = preset_announcement(msg.channel, msg.data1, msg.data2);
    if (preset != 0) {
      this->note_preset_selected_(preset);
    } else {
      ESP_LOGW(TAG, "Preset announcement names memory preset %u, which cannot exist", msg.data2);
    }
    return;
  }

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
