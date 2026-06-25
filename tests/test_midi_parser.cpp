#include <gtest/gtest.h>
#include "midi_parser.h"

using namespace esphome::midi;

// ── Helpers ──────────────────────────────────────────────────────────────────

/// Feed a sequence of bytes; return the message produced by the last byte,
/// asserting that the last byte completes a message and all earlier ones do not.
static MidiMessage feed(MidiParser &p, std::initializer_list<uint8_t> bytes) {
  auto it = bytes.begin();
  auto end = bytes.end();
  while (std::next(it) != end) {
    EXPECT_FALSE(p.parse_byte(*it)) << "Unexpected early completion at byte 0x"
                                    << std::hex << static_cast<int>(*it);
    ++it;
  }
  EXPECT_TRUE(p.parse_byte(*it)) << "Expected completion at last byte";
  return p.last_message();
}

// ── Basic channel voice messages ──────────────────────────────────────────────

TEST(MidiParser, NoteOn) {
  MidiParser p;
  auto msg = feed(p, {0x90, 0x3C, 0x7F});
  EXPECT_EQ(msg.type, MidiMessageType::NOTE_ON);
  EXPECT_EQ(msg.channel, 0);
  EXPECT_EQ(msg.data1, 0x3C);  // middle C
  EXPECT_EQ(msg.data2, 0x7F);  // velocity
}

TEST(MidiParser, NoteOff) {
  MidiParser p;
  auto msg = feed(p, {0x81, 0x3C, 0x00});
  EXPECT_EQ(msg.type, MidiMessageType::NOTE_OFF);
  EXPECT_EQ(msg.channel, 1);
  EXPECT_EQ(msg.data1, 0x3C);
  EXPECT_EQ(msg.data2, 0x00);
}

TEST(MidiParser, ControlChange) {
  MidiParser p;
  auto msg = feed(p, {0xB0, 0x07, 0x40});
  EXPECT_EQ(msg.type, MidiMessageType::CONTROL_CHANGE);
  EXPECT_EQ(msg.channel, 0);
  EXPECT_EQ(msg.data1, 7);    // volume CC
  EXPECT_EQ(msg.data2, 64);   // value
}

TEST(MidiParser, ProgramChange_OneDataByte) {
  MidiParser p;
  // Program Change has only 1 data byte; second status byte must not be needed.
  EXPECT_FALSE(p.parse_byte(0xC0));  // status
  EXPECT_TRUE(p.parse_byte(0x05));   // program
  auto msg = p.last_message();
  EXPECT_EQ(msg.type, MidiMessageType::PROGRAM_CHANGE);
  EXPECT_EQ(msg.channel, 0);
  EXPECT_EQ(msg.data1, 5);
  EXPECT_EQ(msg.data2, 0);
}

TEST(MidiParser, PitchBend) {
  MidiParser p;
  auto msg = feed(p, {0xE2, 0x00, 0x40});
  EXPECT_EQ(msg.type, MidiMessageType::PITCH_BEND);
  EXPECT_EQ(msg.channel, 2);
  EXPECT_EQ(msg.data1, 0x00);
  EXPECT_EQ(msg.data2, 0x40);
}

TEST(MidiParser, ChannelExtracted) {
  MidiParser p;
  // CC on channel 9 (0xB9)
  auto msg = feed(p, {0xB9, 0x01, 0x64});
  EXPECT_EQ(msg.type, MidiMessageType::CONTROL_CHANGE);
  EXPECT_EQ(msg.channel, 9);
}

// ── Running status ────────────────────────────────────────────────────────────

TEST(MidiParser, RunningStatus_TwoCC) {
  MidiParser p;
  // First message establishes running status.
  auto msg1 = feed(p, {0xB0, 0x01, 0x20});
  EXPECT_EQ(msg1.type, MidiMessageType::CONTROL_CHANGE);
  EXPECT_EQ(msg1.data1, 0x01);
  EXPECT_EQ(msg1.data2, 0x20);

  // Second message reuses 0xB0 without repeating the status byte.
  auto msg2 = feed(p, {0x02, 0x40});
  EXPECT_EQ(msg2.type, MidiMessageType::CONTROL_CHANGE);
  EXPECT_EQ(msg2.channel, 0);
  EXPECT_EQ(msg2.data1, 0x02);
  EXPECT_EQ(msg2.data2, 0x40);
}

TEST(MidiParser, RunningStatus_MultipleMessages) {
  MidiParser p;
  feed(p, {0x90, 0x3C, 0x7F});  // Note On establishes running status

  auto msg2 = feed(p, {0x3E, 0x60});
  EXPECT_EQ(msg2.type, MidiMessageType::NOTE_ON);
  EXPECT_EQ(msg2.data1, 0x3E);
  EXPECT_EQ(msg2.data2, 0x60);

  auto msg3 = feed(p, {0x40, 0x00});
  EXPECT_EQ(msg3.type, MidiMessageType::NOTE_ON);
  EXPECT_EQ(msg3.data1, 0x40);
}

// ── System real-time bytes ────────────────────────────────────────────────────

TEST(MidiParser, ActiveSensing_Standalone) {
  MidiParser p;
  EXPECT_TRUE(p.parse_byte(0xFE));
  EXPECT_EQ(p.last_message().type, MidiMessageType::ACTIVE_SENSING);
}

TEST(MidiParser, TimingClock_Standalone) {
  MidiParser p;
  EXPECT_TRUE(p.parse_byte(0xF8));
  EXPECT_EQ(p.last_message().type, MidiMessageType::TIMING_CLOCK);
}

TEST(MidiParser, RealTime_InterleavesMidMessage) {
  MidiParser p;
  // Start a CC message.
  EXPECT_FALSE(p.parse_byte(0xB0));  // status
  EXPECT_FALSE(p.parse_byte(0x07));  // data1

  // Active sensing appears mid-message.
  EXPECT_TRUE(p.parse_byte(0xFE));
  EXPECT_EQ(p.last_message().type, MidiMessageType::ACTIVE_SENSING);

  // CC message continues unaffected.
  EXPECT_TRUE(p.parse_byte(0x64));
  EXPECT_EQ(p.last_message().type, MidiMessageType::CONTROL_CHANGE);
  EXPECT_EQ(p.last_message().data1, 0x07);
  EXPECT_EQ(p.last_message().data2, 0x64);
}

TEST(MidiParser, RealTime_DoesNotResetRunningStatus) {
  MidiParser p;
  feed(p, {0xB0, 0x01, 0x20});    // establish running status on CC

  p.parse_byte(0xF8);             // timing clock — must not clear running status

  auto msg = feed(p, {0x02, 0x40});   // running status still active
  EXPECT_EQ(msg.type, MidiMessageType::CONTROL_CHANGE);
}

// ── SysEx skip ───────────────────────────────────────────────────────────────

TEST(MidiParser, SysEx_Skipped) {
  MidiParser p;
  // SysEx block followed by a CC message.
  EXPECT_FALSE(p.parse_byte(0xF0));  // SysEx start
  EXPECT_FALSE(p.parse_byte(0x41));  // manufacturer id
  EXPECT_FALSE(p.parse_byte(0x10));  // SysEx data
  EXPECT_FALSE(p.parse_byte(0xF7));  // SysEx end

  // CC after SysEx must parse normally.
  auto msg = feed(p, {0xB0, 0x07, 0x40});
  EXPECT_EQ(msg.type, MidiMessageType::CONTROL_CHANGE);
}

TEST(MidiParser, SysEx_ClearsRunningStatus) {
  MidiParser p;
  feed(p, {0xB0, 0x01, 0x20});   // establish running status

  p.parse_byte(0xF0);             // SysEx start clears running status
  p.parse_byte(0xF7);             // SysEx end

  // Next data byte has no status — must be discarded.
  EXPECT_FALSE(p.parse_byte(0x02));
  EXPECT_FALSE(p.parse_byte(0x40));
}

// ── Edge cases ────────────────────────────────────────────────────────────────

TEST(MidiParser, DataWithoutStatus_Discarded) {
  MidiParser p;
  // No status byte sent yet — data bytes must be silently discarded.
  EXPECT_FALSE(p.parse_byte(0x40));
  EXPECT_FALSE(p.parse_byte(0x3C));
}

TEST(MidiParser, NewStatusCancelsPendingData) {
  MidiParser p;
  EXPECT_FALSE(p.parse_byte(0xB0));  // CC status
  EXPECT_FALSE(p.parse_byte(0x07));  // data1, not yet complete

  // New status byte interrupts the pending message.
  EXPECT_FALSE(p.parse_byte(0x90));  // Note On status

  // Note On data follows.
  auto msg = feed(p, {0x3C, 0x7F});
  EXPECT_EQ(msg.type, MidiMessageType::NOTE_ON);
}

TEST(MidiParser, DefaultMessage_IsNone) {
  MidiParser p;
  EXPECT_EQ(p.last_message().type, MidiMessageType::NONE);
  EXPECT_EQ(p.last_message().channel, 0);
}
