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

TEST(GroupMembership, QueueIsSyncgroupBasic) {
  // True when queue_id starts with "syncgroup_" at position 0
  EXPECT_TRUE(queue_is_syncgroup("syncgroup_unnudeym"));
}

TEST(GroupMembership, QueueIsSyncgroupFalse) {
  // False for regular queue (player id)
  EXPECT_FALSE(queue_is_syncgroup("up20f83b0a82ae"));
}

TEST(GroupMembership, QueueIsSyncgroupEmpty) {
  // False for empty string
  EXPECT_FALSE(queue_is_syncgroup(""));
}

TEST(GroupMembership, QueueIsSyncgroupPrefixNotAtStart) {
  // False when "syncgroup_" is not at position 0
  EXPECT_FALSE(queue_is_syncgroup("xsyncgroup_a"));
}

TEST(GroupMembership, GroupLedTruthNotMember) {
  // Not a member -> false, regardless of queue values
  EXPECT_FALSE(group_led_truth(false, "syncgroup_unnudeym", "syncgroup_unnudeym"));
  EXPECT_FALSE(group_led_truth(false, "up20f83b0a82ae", "syncgroup_i5a5xqrf"));
}

TEST(GroupMembership, GroupLedTruthMemberOwnQueue) {
  // Member + own queue id -> true (idle-assigned player stays lit)
  EXPECT_TRUE(group_led_truth(true, "up20f83b0a82ae", "syncgroup_unnudeym"));
}

TEST(GroupMembership, GroupLedTruthMemberSameSyncgroup) {
  // Member + member_queue == leader_queue (same syncgroup) -> true
  EXPECT_TRUE(group_led_truth(true, "syncgroup_unnudeym", "syncgroup_unnudeym"));
}

TEST(GroupMembership, GroupLedTruthMemberDifferentSyncgroup) {
  // Member + member_queue is OTHER syncgroup -> false (stale-membership veto)
  EXPECT_FALSE(group_led_truth(true, "syncgroup_i5a5xqrf", "syncgroup_unnudeym"));
}

TEST(GroupMembership, GroupLedTruthMemberEmptyMemberQueue) {
  // Member + empty member_queue (player unavailable) -> true
  EXPECT_TRUE(group_led_truth(true, "", "syncgroup_unnudeym"));
}

TEST(GroupMembership, GroupLedTruthMemberOtherSyncgroupButLeaderEmpty) {
  // Member + other-syncgroup member_queue BUT leader_queue empty -> true
  // (boot: veto disabled when leader queue unknown)
  EXPECT_TRUE(group_led_truth(true, "syncgroup_i5a5xqrf", ""));
}

}  // namespace esphome::midi::testing
