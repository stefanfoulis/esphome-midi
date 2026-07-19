#include "group_membership.h"
#include <gtest/gtest.h>

namespace esphome::midi::testing {

TEST(GroupMembership, FindsMemberInPythonReprList) {
  const std::string repr = "['media_player.voice_kitchen', 'media_player.office2']";
  EXPECT_TRUE(group_contains(repr, "media_player.voice_kitchen"));
  EXPECT_TRUE(group_contains(repr, "media_player.office2"));
  EXPECT_FALSE(group_contains(repr, "media_player.voice_bedroom_2"));
}

TEST(GroupMembership, PrefixEntityDoesNotFalseMatch) {
  // media_player.office is a strict prefix of media_player.office2.
  const std::string repr = "['media_player.office2']";
  EXPECT_FALSE(group_contains(repr, "media_player.office"));
  const std::string repr2 = "['media_player.office']";
  EXPECT_TRUE(group_contains(repr2, "media_player.office"));
  EXPECT_FALSE(group_contains(repr2, "media_player.office2"));
}

TEST(GroupMembership, EmptyListAndEmptyInputs) {
  EXPECT_FALSE(group_contains("[]", "media_player.x"));
  EXPECT_FALSE(group_contains("", "media_player.x"));
  EXPECT_FALSE(group_contains("['media_player.x']", ""));
}

TEST(GroupMembership, DoubleQuotedReprAlsoWorks) {
  EXPECT_TRUE(group_contains("[\"media_player.x\", \"media_player.y\"]", "media_player.y"));
}

TEST(GroupMembership, SingleElementList) {
  EXPECT_TRUE(group_contains("['media_player.home_assistant_voice_0a82ae']",
                             "media_player.home_assistant_voice_0a82ae"));
}

}  // namespace esphome::midi::testing
