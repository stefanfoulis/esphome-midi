#include "midi_component.h"
#include "midi_output.h"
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
  this->check_uart_settings(31250);
}

void MidiComponent::send_control_change(uint8_t channel, uint8_t controller, uint8_t value) {
  auto bytes = encode_control_change(channel - 1, controller, value);
  this->write_array(bytes.data(), bytes.size());
}

void MidiComponent::send_note_on(uint8_t channel, uint8_t note, uint8_t velocity) {
  auto bytes = encode_note_on(channel - 1, note, velocity);
  this->write_array(bytes.data(), bytes.size());
}

void MidiComponent::send_note_off(uint8_t channel, uint8_t note, uint8_t velocity) {
  auto bytes = encode_note_off(channel - 1, note, velocity);
  this->write_array(bytes.data(), bytes.size());
}

void MidiComponent::send_program_change(uint8_t channel, uint8_t program) {
  auto bytes = encode_program_change(channel - 1, program);
  this->write_array(bytes.data(), bytes.size());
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
