#pragma once

#include <cstdint>

namespace esphome::midi {

enum class MidiMessageType : uint8_t {
  NOTE_OFF = 0x80,
  NOTE_ON = 0x90,
  POLY_AFTERTOUCH = 0xA0,
  CONTROL_CHANGE = 0xB0,
  PROGRAM_CHANGE = 0xC0,
  CHANNEL_PRESSURE = 0xD0,
  PITCH_BEND = 0xE0,
  SYSTEM = 0xF0,
  NONE = 0x00,
};

struct MidiMessage {
  MidiMessageType type{MidiMessageType::NONE};
  uint8_t channel{0};   // 0-15
  uint8_t data1{0};
  uint8_t data2{0};
};

/// Stateful byte-wise MIDI parser with running-status support.
class MidiParser {
 public:
  /// Feed one byte from the UART RX stream.
  /// Returns true if a complete message was assembled (available in last_message()).
  bool parse_byte(uint8_t byte);

  const MidiMessage &last_message() const { return message_; }

 private:
  MidiMessage message_;

  uint8_t running_status_{0};
  uint8_t data_buf_[2]{};
  uint8_t data_count_{0};   // bytes received so far for current message
  uint8_t data_needed_{0};  // total data bytes expected
};

}  // namespace esphome::midi
