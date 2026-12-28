#pragma once

#include <atomic>
#include <string>
#include <vector>

#include "esphome/core/component.h"
#include "esphome/components/uart/uart.h"
#include "bcl_layout.h"
#include "echo_probe.h"
#include "midi_parser.h"

namespace esphome::midi {

// Entities subscribe through these lightweight interfaces, so the component
// never includes the platform headers (ESPHome only packages the platform
// subdirectories that are actually used in the YAML).
class MidiMessageListener {
 public:
  virtual void handle_message(const MidiMessage &msg) = 0;
  // Re-transmit the entity's current value to the device. Output entities
  // (number/switch) override this; input-only entities keep the no-op.
  virtual void resend_state() {}
  // Called once from the parent's setup(): entities that follow a Home
  // Assistant entity subscribe here (sync feature). Default no-op.
  virtual void setup_sync() {}
  // Publish-rate throttle: the parent sets the interval and ticks each loop so
  // entities can flush a held (trailing/resting) value. Input entities that
  // throttle override these; others keep the no-ops.
  virtual void set_publish_throttle(uint32_t interval_ms) {}
  virtual void loop_publish(uint32_t now_ms) {}
  // Group-matrix coordination: cancel any deferred join this entity holds for
  // `member` (another button just took over that player). Default no-op.
  virtual void cancel_group_command(const std::string &member) {}
};

class MidiPresetListener {
 public:
  /// The surface is now on memory preset `preset` (1-32). Sent by the surface
  /// on every selection — its PRESET buttons, a Program Change, or a recall
  /// from this component (see PRESET_ANNOUNCE_CC in bcl_layout.h).
  virtual void on_preset_selected(uint8_t preset) = 0;
};

class MidiConnectionListener {
 public:
  virtual void on_connection(bool connected) = 0;
  // Echo-probe transition: true when our own output is detected coming back
  // on the input (output is muted until this clears). Default no-op since
  // most listeners only care about connection state.
  virtual void on_echo(bool echo) {}
  // ActionCheck transition: true when Home Assistant is found to be
  // rejecting this device's actions (see action_check.h). Default no-op
  // since most listeners only care about connection state.
  virtual void on_actions_blocked(bool blocked) {}
};

class MidiComponent : public Component, public uart::UARTDevice {
 public:
  void setup() override;
  void loop() override;
  void dump_config() override;

  float get_setup_priority() const override { return setup_priority::DATA; }

  // Configuration setters (called from Python-generated code).

  /// channel: 0 = OMNI (all channels), 1–16 = specific MIDI channel.
  void set_channel(uint8_t channel) { this->channel_ = channel; }

  /// active_sensing_timeout_ms: 0 = disabled; otherwise mark disconnected
  /// when no 0xFE byte arrives within this window.
  void set_active_sensing_timeout(uint32_t ms) { this->active_sensing_timeout_ms_ = ms; }

  /// publish_throttle_ms: 0 = publish every device update; otherwise rate-limit
  /// each entity's device-driven publishes to one per this window, with a
  /// trailing publish of the resting value. Propagated to entities in setup().
  void set_publish_throttle(uint32_t interval_ms) { this->publish_throttle_ms_ = interval_ms; }

  // Sub-entity registration. Platform entities self-register through the
  // listener interfaces above, keeping this component free of platform types.
  void register_message_listener(MidiMessageListener *listener) {
    this->message_listeners_.push_back(listener);
  }
  void register_connection_listener(MidiConnectionListener *listener) {
    this->connection_listeners_.push_back(listener);
  }
  void register_preset_listener(MidiPresetListener *listener) {
    this->preset_listeners_.push_back(listener);
  }

  // MIDI transmission (UART TX). `channel` is 1–16.
  void send_control_change(uint8_t channel, uint8_t controller, uint8_t value);
  void send_note_on(uint8_t channel, uint8_t note, uint8_t velocity);
  void send_note_off(uint8_t channel, uint8_t note, uint8_t velocity);
  void send_program_change(uint8_t channel, uint8_t program);
  void send_sysex(const std::vector<uint8_t> &data);
  /// Program both memory presets, the power-on preset and a closing recall
  /// into the surface (see bcl_layout.h).
  void send_bcl_preset();
  void suppress_incoming_ms(uint32_t ms) { suppress_until_ms_ = millis() + ms; }

  /// Switch the surface to memory preset `preset` (1-32). The surface's own
  /// announcement of the new preset is what updates active_preset().
  void select_preset(uint8_t preset);

  /// Memory preset the surface loads at power-on (0 = the one that was active
  /// when it was switched off). Remembered for the next full upload and
  /// written to the surface right away while it is connected.
  void set_startup_preset(uint8_t preset);

  /// Adopt a startup preset restored from flash: the surface already holds
  /// this value, so it is only remembered, never sent.
  void restore_startup_preset(uint8_t preset) { this->startup_preset_ = preset; }
  uint8_t startup_preset() const { return this->startup_preset_; }

  /// Memory preset the surface is on, 0 while it has not announced one since
  /// boot. Element values are not part of a memory preset, so every announced
  /// switch is followed by a resync().
  uint8_t active_preset() const { return this->active_preset_; }

  /// true while an echo probe has detected our own output looping back on
  /// the input; all output to the surface is muted until it clears.
  bool echo_detected() const { return this->echo_probe_.detected(); }

  // Group-matrix coordination: broadcast "another button took over `member`"
  // to every listener except the presser (see
  // MidiMessageListener::cancel_group_command). Receivers drop their deferred
  // join/play (at most ONE join in flight per player) and optimistically clear
  // their LED, so rapid presses across the channel rows cannot race into dual
  // membership or stale-lit LEDs.
  void cancel_group_commands(const std::string &member, MidiMessageListener *except = nullptr) {
    for (auto *listener : this->message_listeners_) {
      if (listener != except)
        listener->cancel_group_command(member);
    }
  }

  // Force-push every output entity's current value to the device — manual
  // resync after the device was power-cycled out from under us.
  void resync();

 protected:
  void dispatch_(const MidiMessage &msg);
  void set_connected_(bool connected);
  /// Hands a BCL chain to the upload task, which paces it to the surface.
  /// `adopt_preset` (0 = none) is the preset the chain recalls when its
  /// announcement cannot be heard, i.e. when the chain suppresses input.
  /// Returns false, with a warning naming `what`, when the surface cannot be
  /// programmed right now.
  bool send_bcl_chain_(std::vector<std::string> &&lines, const char *what, uint32_t suppress_ms,
                       uint8_t adopt_preset);
  /// Record, announce and act on the surface having switched preset.
  void note_preset_selected_(uint8_t preset);
  bool channel_matches_(uint8_t msg_channel) const;
  // Single gate for every output write: drops the bytes while the echo probe
  // has detected our own output looping back, so a feedback loop stays quiet
  // instead of flooding the HA API with device-driven updates.
  void write_midi_(const uint8_t *data, size_t len);

  // Single hook for status_set_warning()/status_clear_warning(): the echo
  // probe and the HA-action check each have their own warning condition, and
  // one must not clear the LED while the other is still active.
  void update_status_warning_();

  MidiParser parser_;
  EchoProbe echo_probe_;
  bool echo_muted_{false};
  // Tracks the HA-action check's last published verdict; the check itself is
  // a single process-wide instance owned by ha_actions.h (action_check.h), so
  // one verdict covers every sync entity's actions.
  bool actions_blocked_{false};

  uint8_t channel_{0};               // 0 = OMNI
  uint32_t active_sensing_timeout_ms_{0};
  uint32_t last_active_sensing_ms_{0};
  bool connected_{false};
  uint32_t publish_throttle_ms_{50};
  uint32_t suppress_until_ms_{0};

  uint8_t active_preset_{0};  // 0 = nothing announced since boot
  uint8_t startup_preset_{STARTUP_PRESET_LAST};

  // BCL upload. The lines live here so they outlive the sending task; the
  // task only ever reads them and sets `bcl_sent_` as its last act, so the
  // loop owns every other transition (and frees the lines).
  std::vector<std::string> bcl_lines_;
  std::atomic<bool> bcl_sending_{false};
  std::atomic<bool> bcl_sent_{false};
  uint8_t bcl_adopt_preset_{0};
  // A preset switch announced while the task holds the UART: resyncing then
  // would interleave CC bytes into a half-written SysEx frame.
  bool resync_pending_{false};

  std::vector<MidiMessageListener *> message_listeners_;
  std::vector<MidiConnectionListener *> connection_listeners_;
  std::vector<MidiPresetListener *> preset_listeners_;
};

}  // namespace esphome::midi
