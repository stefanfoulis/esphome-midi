#pragma once

#include <array>
#include <cstdint>

namespace esphome::midi {

/// Encode MIDI messages into raw byte sequences ready for UART TX.
/// All functions return fixed-size arrays (no heap allocation).

/// CC: status(0xBn) + controller + value
std::array<uint8_t, 3> encode_control_change(uint8_t channel, uint8_t controller, uint8_t value);

/// Note On: status(0x9n) + note + velocity
std::array<uint8_t, 3> encode_note_on(uint8_t channel, uint8_t note, uint8_t velocity);

/// Note Off: status(0x8n) + note + velocity
std::array<uint8_t, 3> encode_note_off(uint8_t channel, uint8_t note, uint8_t velocity);

/// Program Change: status(0xCn) + program
std::array<uint8_t, 2> encode_program_change(uint8_t channel, uint8_t program);

}  // namespace esphome::midi
