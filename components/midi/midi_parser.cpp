#include "midi_parser.h"

namespace esphome::midi {

// Data bytes required per channel voice message type nibble.
// Index = (status_byte >> 4) - 8, covering 0x8n–0xEn.
static constexpr uint8_t DATA_BYTES[7] = {
    2,  // 0x8n Note Off
    2,  // 0x9n Note On
    2,  // 0xAn Poly Aftertouch
    2,  // 0xBn Control Change
    1,  // 0xCn Program Change
    1,  // 0xDn Channel Pressure
    2,  // 0xEn Pitch Bend
};

bool MidiParser::parse_byte(uint8_t byte) {
  // ── System real-time (0xF8–0xFF) ─────────────────────────────────────────
  // These single-byte messages can appear at any point in the stream and must
  // not disturb running status or the current multi-byte message in progress.
  if (byte >= 0xF8) {
    message_ = MidiMessage{static_cast<MidiMessageType>(byte), 0, 0, 0};
    return true;
  }

  // ── Status byte (high bit set, 0x80–0xF7) ────────────────────────────────
  if (byte & 0x80) {
    if (byte == 0xF0) {
      // SysEx start – consume everything until 0xF7.
      in_sysex_ = true;
      running_status_ = 0;
      data_count_ = 0;
      data_needed_ = 0;
      return false;
    }
    if (byte == 0xF7) {
      // SysEx end.
      in_sysex_ = false;
      running_status_ = 0;
      data_count_ = 0;
      data_needed_ = 0;
      return false;
    }
    if (byte >= 0xF1) {
      // Other system common (0xF1 MTC, 0xF2 SPP, 0xF3 Song Select, 0xF6 Tune).
      // Cancel running status; skip their data bytes for now.
      in_sysex_ = false;
      running_status_ = 0;
      data_count_ = 0;
      data_needed_ = 0;
      return false;
    }

    // Channel voice status (0x80–0xEF).
    in_sysex_ = false;
    running_status_ = byte;
    data_count_ = 0;
    data_needed_ = DATA_BYTES[(byte >> 4) - 8];
    return false;
  }

  // ── Data byte (high bit clear, 0x00–0x7F) ────────────────────────────────
  if (in_sysex_) {
    return false;  // discard SysEx payload
  }
  if (running_status_ == 0) {
    return false;  // no active status context – discard
  }

  data_buf_[data_count_++] = byte;

  if (data_count_ < data_needed_) {
    return false;  // still waiting for more data bytes
  }

  // Message complete.
  message_.type = static_cast<MidiMessageType>(running_status_ & 0xF0);
  message_.channel = running_status_ & 0x0F;
  message_.data1 = data_buf_[0];
  message_.data2 = (data_needed_ >= 2) ? data_buf_[1] : 0;
  data_count_ = 0;  // running_status_ stays for next message
  return true;
}

}  // namespace esphome::midi
