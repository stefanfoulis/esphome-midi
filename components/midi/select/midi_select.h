#pragma once

#include <cstdint>

#include "esphome/components/select/select.h"
#include "esphome/core/component.h"
#include "esphome/core/preferences.h"
#include "../midi_component.h"

namespace esphome::midi {

enum class MidiSelectType : uint8_t {
  ACTIVE_PRESET = 0,   ///< options[i] = memory preset i+1
  STARTUP_PRESET = 1,  ///< options[0] = last used, options[i] = memory preset i
};

/// Picks one of the surface's memory presets.
///
/// ACTIVE_PRESET switches the live layout: selecting an option recalls that
/// memory preset. Its state is not optimistic — it follows the surface's own
/// announcement, so pressing the surface's PRESET buttons moves it too, and
/// it stays stateless until the surface has announced a preset.
///
/// STARTUP_PRESET picks the layout the surface comes up in after a power
/// cycle ("Last used" plus one option per memory preset). The surface stores
/// that setting itself, so this entity only restores its own state across
/// reboots of this device and hands it to the component, which writes it to
/// the surface on a user change and with every full upload.
class MidiSelect : public select::Select, public Component, public MidiPresetListener {
 public:
  void set_parent(MidiComponent *parent) { this->parent_ = parent; }
  void set_select_type(MidiSelectType type) { this->type_ = type; }

  void setup() override;
  void dump_config() override;
  // After the MIDI component (setup_priority::DATA), whose startup preset the
  // restored state is pushed into.
  float get_setup_priority() const override { return setup_priority::DATA - 1.0f; }

  void on_preset_selected(uint8_t preset) override;

 protected:
  void control(size_t index) override;

  MidiComponent *parent_{nullptr};
  MidiSelectType type_{MidiSelectType::ACTIVE_PRESET};
  // STARTUP_PRESET only: the surface's setting survives a reboot of this
  // device, so the entity has to restore the matching state itself.
  ESPPreferenceObject pref_{};
};

}  // namespace esphome::midi
