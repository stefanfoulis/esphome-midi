#include <gtest/gtest.h>
#include "midi_parser.h"

using namespace esphome::midi;

// Phase 0: trivial smoke tests — just verify the types exist and are usable.

TEST(MidiParser, Instantiates) {
  MidiParser parser;
  // Default message should be NONE type.
  EXPECT_EQ(parser.last_message().type, MidiMessageType::NONE);
}

TEST(MidiParser, ParseByteReturnsFalseOnStub) {
  MidiParser parser;
  // Stub parse_byte() always returns false (no message assembled).
  EXPECT_FALSE(parser.parse_byte(0x90));
  EXPECT_FALSE(parser.parse_byte(0x3C));
  EXPECT_FALSE(parser.parse_byte(0x7F));
}

TEST(MidiMessage, DefaultFields) {
  MidiMessage msg;
  EXPECT_EQ(msg.type, MidiMessageType::NONE);
  EXPECT_EQ(msg.channel, 0);
  EXPECT_EQ(msg.data1, 0);
  EXPECT_EQ(msg.data2, 0);
}
