#include <gtest/gtest.h>

#include <algorithm>
#include <string>
#include <vector>

#include "bcl_layout.h"

using namespace esphome::midi;

namespace {

// The P1 element definitions as they were uploaded before the layout became a
// generator. P1 is the surface people already have programmed, so these lines
// must survive every change to the generator verbatim.
const char *const P1_ELEMENTS[] = {
    "$fader 1", "  .easypar CC 1 1 0 127 absolute", "  .motor on",
    "$fader 2", "  .easypar CC 1 2 0 127 absolute", "  .motor on",
    "$fader 3", "  .easypar CC 1 3 0 127 absolute", "  .motor on",
    "$fader 4", "  .easypar CC 1 4 0 127 absolute", "  .motor on",
    "$fader 5", "  .easypar CC 1 5 0 127 absolute", "  .motor on",
    "$fader 6", "  .easypar CC 1 6 0 127 absolute", "  .motor on",
    "$fader 7", "  .easypar CC 1 7 0 127 absolute", "  .motor on",
    "$fader 8", "  .easypar CC 1 8 0 127 absolute", "  .motor on",
    "$encoder 1", "  .easypar CC 1 11 0 127 absolute", "  .showvalue on", "  .mode bar/off",
    "$encoder 2", "  .easypar CC 1 12 0 127 absolute", "  .showvalue on", "  .mode bar/off",
    "$encoder 3", "  .easypar CC 1 13 0 127 absolute", "  .showvalue on", "  .mode bar/off",
    "$encoder 4", "  .easypar CC 1 14 0 127 absolute", "  .showvalue on", "  .mode bar/off",
    "$encoder 5", "  .easypar CC 1 15 0 127 absolute", "  .showvalue on", "  .mode bar/off",
    "$encoder 6", "  .easypar CC 1 16 0 127 absolute", "  .showvalue on", "  .mode bar/off",
    "$encoder 7", "  .easypar CC 1 17 0 127 absolute", "  .showvalue on", "  .mode bar/off",
    "$encoder 8", "  .easypar CC 1 18 0 127 absolute", "  .showvalue on", "  .mode bar/off",
    "$button 1", "  .easypar CC 1 51 127 0 toggleon", "  .default 0",
    "$button 2", "  .easypar CC 1 52 127 0 toggleon", "  .default 0",
    "$button 3", "  .easypar CC 1 53 127 0 toggleon", "  .default 0",
    "$button 4", "  .easypar CC 1 54 127 0 toggleon", "  .default 0",
    "$button 5", "  .easypar CC 1 55 127 0 toggleon", "  .default 0",
    "$button 6", "  .easypar CC 1 56 127 0 toggleon", "  .default 0",
    "$button 7", "  .easypar CC 1 57 127 0 toggleon", "  .default 0",
    "$button 8", "  .easypar CC 1 58 127 0 toggleon", "  .default 0",
    "$button 33", "  .easypar CC 1 91 127 0 toggleon", "  .default 0",
    "$button 34", "  .easypar CC 1 92 127 0 toggleon", "  .default 0",
    "$button 35", "  .easypar CC 1 93 127 0 toggleon", "  .default 0",
    "$button 36", "  .easypar CC 1 94 127 0 toggleon", "  .default 0",
    "$button 37", "  .easypar CC 1 95 127 0 toggleon", "  .default 0",
    "$button 38", "  .easypar CC 1 96 127 0 toggleon", "  .default 0",
    "$button 39", "  .easypar CC 1 97 127 0 toggleon", "  .default 0",
    "$button 40", "  .easypar CC 1 98 127 0 toggleon", "  .default 0",
    "$button 41", "  .easypar CC 1 99 127 0 toggleon", "  .default 0",
    "$button 42", "  .easypar CC 1 100 127 0 toggleon", "  .default 0",
    "$button 43", "  .easypar CC 1 101 127 0 toggleon", "  .default 0",
    "$button 44", "  .easypar CC 1 102 127 0 toggleon", "  .default 0",
    "$button 45", "  .easypar CC 1 103 127 0 toggleon", "  .default 0",
    "$button 46", "  .easypar CC 1 104 127 0 toggleon", "  .default 0",
    "$button 47", "  .easypar CC 1 105 127 0 toggleon", "  .default 0",
    "$button 48", "  .easypar CC 1 106 127 0 toggleon", "  .default 0",
    "$button 49", "  .easypar CC 1 107 127 0 toggleon", "  .default 0",
    "$button 50", "  .easypar CC 1 108 127 0 toggleon", "  .default 0",
    "$button 51", "  .easypar CC 1 109 127 0 toggleon", "  .default 0",
    "$button 52", "  .easypar CC 1 110 127 0 toggleon", "  .default 0",
    "$button 57", "  .easypar CC 1 111 127 0 toggleon", "  .default 0",
    "$button 58", "  .easypar CC 1 112 127 0 toggleon", "  .default 0",
    "$button 59", "  .easypar CC 1 113 127 0 toggleon", "  .default 0",
    "$button 60", "  .easypar CC 1 114 127 0 toggleon", "  .default 0",
};
constexpr size_t P1_ELEMENT_COUNT = sizeof(P1_ELEMENTS) / sizeof(P1_ELEMENTS[0]);

// $preset + 6 dot statements, then the elements, then $store.
constexpr size_t PRESET_HEADER_LINES = 7;
constexpr size_t PRESET_LINES = PRESET_HEADER_LINES + P1_ELEMENT_COUNT + 1;

size_t index_of(const std::vector<std::string> &lines, const std::string &needle) {
  const auto it = std::find(lines.begin(), lines.end(), needle);
  EXPECT_NE(it, lines.end()) << "line not found: " << needle;
  return static_cast<size_t>(it - lines.begin());
}

// The dot statements of the preset block that starts at `preset_start`.
std::vector<std::string> preset_header(const std::vector<std::string> &lines, size_t preset_start) {
  return std::vector<std::string>(lines.begin() + preset_start, lines.begin() + preset_start + PRESET_HEADER_LINES);
}

}  // namespace

TEST(BclLayout, ChainHasBothPresetsAndATail) {
  const auto lines = bcl_layout_lines(STARTUP_PRESET_LAST);
  // $rev + two preset blocks + $global/.startup + $recall + $end
  ASSERT_EQ(lines.size(), 1 + 2 * PRESET_LINES + 4);
  EXPECT_EQ(lines.front(), "$rev F1");
  EXPECT_EQ(lines[1], "$preset");
  EXPECT_EQ(lines[PRESET_LINES], "$store 1");
  EXPECT_EQ(lines[1 + PRESET_LINES], "$preset");
  EXPECT_EQ(lines[2 * PRESET_LINES], "$store 2");
}

TEST(BclLayout, P1ElementsAreUnchanged) {
  const auto lines = bcl_layout_lines(STARTUP_PRESET_LAST);
  ASSERT_GE(lines.size(), 1 + PRESET_LINES);
  for (size_t i = 0; i < P1_ELEMENT_COUNT; i++) {
    EXPECT_EQ(lines[1 + PRESET_HEADER_LINES + i], P1_ELEMENTS[i]) << "element line " << i;
  }
}

TEST(BclLayout, BothPresetsRequestAndAnnounceThemselves) {
  const auto lines = bcl_layout_lines(STARTUP_PRESET_LAST);
  const std::vector<std::string> p1 = preset_header(lines, 1);
  const std::vector<std::string> p2 = preset_header(lines, 1 + PRESET_LINES);

  // Order matters: $preset resets every preset setting, and `.init` must not
  // separate `.request`/`.tx` from their own $preset.
  EXPECT_EQ(p1, (std::vector<std::string>{"$preset", "  .name 'HA Ctrl'", "  .snapshot off", "  .request on",
                                          "  .egroups 1", "  .tx $BF $76 $01", "  .init"}));
  EXPECT_EQ(p2, (std::vector<std::string>{"$preset", "  .name 'Lights'", "  .snapshot off", "  .request on",
                                          "  .egroups 1", "  .tx $BF $76 $02", "  .init"}));
}

TEST(BclLayout, P2IsOnChannelTwoWithMomentaryKeyRows) {
  const auto lines = bcl_layout_lines(STARTUP_PRESET_LAST);
  const size_t p2 = 1 + PRESET_LINES;
  const std::vector<std::string> body(lines.begin() + p2 + PRESET_HEADER_LINES,
                                      lines.begin() + p2 + PRESET_HEADER_LINES + P1_ELEMENT_COUNT);

  // Same elements and CC numbers as P1, one channel up.
  EXPECT_EQ(body[0], "$fader 1");
  EXPECT_EQ(body[1], "  .easypar CC 2 1 0 127 absolute");
  EXPECT_EQ(body[2], "  .motor on");
  EXPECT_EQ(body[index_of(body, "$fader 8") + 1], "  .easypar CC 2 8 0 127 absolute");
  EXPECT_EQ(body[index_of(body, "$encoder 1") + 1], "  .easypar CC 2 11 0 127 absolute");
  EXPECT_EQ(body[index_of(body, "$encoder 8") + 1], "  .easypar CC 2 18 0 127 absolute");
  EXPECT_EQ(body[index_of(body, "$button 1") + 1], "  .easypar CC 2 51 127 0 toggleon");
  EXPECT_EQ(body[index_of(body, "$button 8") + 1], "  .easypar CC 2 58 127 0 toggleon");

  // Key rows 33-48: momentary, 127 on press and 0 on release.
  for (int button = 33; button <= 48; button++) {
    const size_t at = index_of(body, "$button " + std::to_string(button));
    EXPECT_EQ(body[at + 1], "  .easypar CC 2 " + std::to_string(58 + button) + " 127 0 toggleoff");
  }
  // User keys and ENCODER GROUPS keys stay latching.
  EXPECT_EQ(body[index_of(body, "$button 49") + 1], "  .easypar CC 2 107 127 0 toggleon");
  EXPECT_EQ(body[index_of(body, "$button 52") + 1], "  .easypar CC 2 110 127 0 toggleon");
  EXPECT_EQ(body[index_of(body, "$button 57") + 1], "  .easypar CC 2 111 127 0 toggleon");
  EXPECT_EQ(body[index_of(body, "$button 60") + 1], "  .easypar CC 2 114 127 0 toggleon");
}

TEST(BclLayout, StartupLastEndsOnPresetOne) {
  const auto lines = bcl_layout_lines(STARTUP_PRESET_LAST);
  const std::vector<std::string> tail(lines.end() - 4, lines.end());
  // "last" names no preset, so the chain leaves the surface on P1.
  EXPECT_EQ(tail, (std::vector<std::string>{"$global", "  .startup last", "$recall 1", "$end"}));
}

TEST(BclLayout, StartupPresetEndsOnThatPreset) {
  const auto lines = bcl_layout_lines(2);
  const std::vector<std::string> tail(lines.end() - 4, lines.end());
  EXPECT_EQ(tail, (std::vector<std::string>{"$global", "  .startup 2", "$recall 2", "$end"}));
  EXPECT_EQ(bcl_recall_preset(2), 2);
  EXPECT_EQ(bcl_recall_preset(STARTUP_PRESET_LAST), 1);
}

TEST(BclLayout, ShortChains) {
  EXPECT_EQ(bcl_recall_lines(2), (std::vector<std::string>{"$rev F1", "$recall 2", "$end"}));
  EXPECT_EQ(bcl_startup_lines(STARTUP_PRESET_LAST),
            (std::vector<std::string>{"$rev F1", "$global", "  .startup last", "$end"}));
  EXPECT_EQ(bcl_startup_lines(32), (std::vector<std::string>{"$rev F1", "$global", "  .startup 32", "$end"}));
}

TEST(BclFrame, EncodesHeaderTextAndFourteenBitIndex) {
  const auto frame = bcl_frame(0, "$end");
  ASSERT_EQ(frame.size(), 8u + 4u);
  const std::vector<uint8_t> header(frame.begin(), frame.begin() + 8);
  EXPECT_EQ(header, (std::vector<uint8_t>{0x00, 0x20, 0x32, 0x7F, 0x14, 0x20, 0x00, 0x00}));
  EXPECT_EQ(std::string(frame.begin() + 8, frame.end()), "$end");
}

TEST(BclFrame, SplitsIndicesAboveOneTwentySeven) {
  // A full chain is longer than 128 lines, so the index must use both bytes.
  EXPECT_EQ(bcl_frame(127, "x")[6], 0x00);
  EXPECT_EQ(bcl_frame(127, "x")[7], 0x7F);
  EXPECT_EQ(bcl_frame(128, "x")[6], 0x01);
  EXPECT_EQ(bcl_frame(128, "x")[7], 0x00);
  EXPECT_EQ(bcl_frame(200, "x")[6], 0x01);
  EXPECT_EQ(bcl_frame(200, "x")[7], 72);
  EXPECT_EQ(bcl_frame(16383, "x")[6], 0x7F);
  EXPECT_EQ(bcl_frame(16383, "x")[7], 0x7F);
}

TEST(PresetAnnouncement, AcceptsOnlyTheAnnouncementControlChange) {
  const uint8_t channel = PRESET_ANNOUNCE_CHANNEL - 1;  // 0-based, as on the wire
  EXPECT_TRUE(is_preset_announcement(channel, PRESET_ANNOUNCE_CC));
  EXPECT_EQ(preset_announcement(channel, PRESET_ANNOUNCE_CC, 1), 1);
  EXPECT_EQ(preset_announcement(channel, PRESET_ANNOUNCE_CC, 32), 32);

  // Another channel, or the echo probe's controller next door, is not ours.
  EXPECT_FALSE(is_preset_announcement(0, PRESET_ANNOUNCE_CC));
  EXPECT_EQ(preset_announcement(0, PRESET_ANNOUNCE_CC, 1), 0);
  EXPECT_FALSE(is_preset_announcement(channel, 119));
  EXPECT_EQ(preset_announcement(channel, 119, 1), 0);
}

TEST(PresetAnnouncement, RejectsImpossiblePresetNumbers) {
  const uint8_t channel = PRESET_ANNOUNCE_CHANNEL - 1;
  // The announcement carries the preset number, and a B-Control has 32.
  EXPECT_EQ(preset_announcement(channel, PRESET_ANNOUNCE_CC, 0), 0);
  EXPECT_EQ(preset_announcement(channel, PRESET_ANNOUNCE_CC, 33), 0);
  EXPECT_EQ(preset_announcement(channel, PRESET_ANNOUNCE_CC, 127), 0);
}
