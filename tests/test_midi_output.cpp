#include <gtest/gtest.h>
#include "midi_output.h"

using namespace esphome::midi;

// Phase 0: smoke tests — verify encode functions return the right byte layout.

TEST(MidiOutput, EncodeControlChange) {
  auto msg = encode_control_change(0, 7, 64);
  EXPECT_EQ(msg[0], 0xB0);  // CC status, channel 0
  EXPECT_EQ(msg[1], 7);     // controller #7
  EXPECT_EQ(msg[2], 64);    // value
}

TEST(MidiOutput, EncodeControlChangeChannelMasked) {
  auto msg = encode_control_change(15, 1, 127);
  EXPECT_EQ(msg[0], 0xBF);  // channel 15
}

TEST(MidiOutput, EncodeNoteOn) {
  auto msg = encode_note_on(0, 60, 100);
  EXPECT_EQ(msg[0], 0x90);
  EXPECT_EQ(msg[1], 60);
  EXPECT_EQ(msg[2], 100);
}

TEST(MidiOutput, EncodeNoteOff) {
  auto msg = encode_note_off(1, 60, 0);
  EXPECT_EQ(msg[0], 0x81);
  EXPECT_EQ(msg[1], 60);
  EXPECT_EQ(msg[2], 0);
}

TEST(MidiOutput, EncodeProgramChange) {
  auto msg = encode_program_change(2, 5);
  EXPECT_EQ(msg[0], 0xC2);
  EXPECT_EQ(msg[1], 5);
}
