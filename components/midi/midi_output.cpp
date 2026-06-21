#include "midi_output.h"

namespace esphome::midi {

// Phase 0 stubs: correct signatures, placeholder return values.
// Real encoding implemented in Phase 2.

std::array<uint8_t, 3> encode_control_change(uint8_t channel, uint8_t controller, uint8_t value) {
  return {static_cast<uint8_t>(0xB0 | (channel & 0x0F)), controller, value};
}

std::array<uint8_t, 3> encode_note_on(uint8_t channel, uint8_t note, uint8_t velocity) {
  return {static_cast<uint8_t>(0x90 | (channel & 0x0F)), note, velocity};
}

std::array<uint8_t, 3> encode_note_off(uint8_t channel, uint8_t note, uint8_t velocity) {
  return {static_cast<uint8_t>(0x80 | (channel & 0x0F)), note, velocity};
}

std::array<uint8_t, 2> encode_program_change(uint8_t channel, uint8_t program) {
  return {static_cast<uint8_t>(0xC0 | (channel & 0x0F)), program};
}

}  // namespace esphome::midi
