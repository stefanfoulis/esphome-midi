#pragma once

#include <cstdint>

namespace esphome::midi {

enum class MidiMessageType : uint8_t {
  NONE = 0x00,
  // Channel voice messages (low nibble = channel 0-15)
  NOTE_OFF = 0x80,
  NOTE_ON = 0x90,
  POLY_AFTERTOUCH = 0xA0,
  CONTROL_CHANGE = 0xB0,
  PROGRAM_CHANGE = 0xC0,
  CHANNEL_PRESSURE = 0xD0,
  PITCH_BEND = 0xE0,
  // System real-time (single byte, can appear mid-stream)
  TIMING_CLOCK = 0xF8,
  START = 0xFA,
  CONTINUE = 0xFB,
  STOP = 0xFC,
  ACTIVE_SENSING = 0xFE,
  SYSTEM_RESET = 0xFF,
};

struct MidiMessage {
  MidiMessageType type{MidiMessageType::NONE};
  uint8_t channel{0};  // 0-15 for channel voice messages
  uint8_t data1{0};
  uint8_t data2{0};
};

/// Stateful byte-wise MIDI parser with running-status and real-time support.
///
/// Feed one byte at a time via parse_byte(). Returns true when a complete
/// message is available in last_message(). System real-time bytes (0xF8-0xFF)
/// are dispatched immediately without disturbing parser state. SysEx (0xF0)
/// bytes are skipped until the matching 0xF7.
class MidiParser {
 public:
  /// Feed one byte from the UART RX stream.
  /// Returns true when a complete message is assembled in last_message().
  bool parse_byte(uint8_t byte);

  const MidiMessage &last_message() const { return message_; }

 private:
  MidiMessage message_{};

  uint8_t running_status_{0};  // last channel voice status byte (0 = none)
  bool in_sysex_{false};       // inside 0xF0 … 0xF7 block
  uint8_t data_buf_[2]{};
  uint8_t data_count_{0};   // data bytes received for current message
  uint8_t data_needed_{0};  // data bytes expected for current message
};

}  // namespace esphome::midi
