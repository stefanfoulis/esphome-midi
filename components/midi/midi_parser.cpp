#include "midi_parser.h"

namespace esphome::midi {

// Number of data bytes expected for each status nibble (0x8–0xE).
// Index = (status >> 4) - 8.
static constexpr uint8_t DATA_BYTES[7] = {2, 2, 2, 2, 1, 1, 2};

bool MidiParser::parse_byte(uint8_t byte) {
  // Phase 0 stub: parser exists but does nothing yet.
  // Real implementation comes in Phase 1.
  (void)byte;
  return false;
}

}  // namespace esphome::midi
