#pragma once

#include <string>

namespace esphome {
namespace midi {

/// True if `entity_id` occurs as a whole element inside a Home Assistant
/// list-attribute string like "['media_player.a', 'media_player.b']".
///
/// The attribute arrives as the Python repr of the list, so entries are quoted
/// with ' or ". A plain substring search is unsafe ("media_player.office" is a
/// prefix of "media_player.office2"), so each match must be delimited by
/// quotes on both sides.
inline bool group_contains(const std::string &members_repr, const std::string &entity_id) {
  if (entity_id.empty())
    return false;
  size_t pos = 0;
  while ((pos = members_repr.find(entity_id, pos)) != std::string::npos) {
    const char before = pos > 0 ? members_repr[pos - 1] : '\0';
    const size_t end = pos + entity_id.size();
    const char after = end < members_repr.size() ? members_repr[end] : '\0';
    if ((before == '\'' || before == '"') && (after == '\'' || after == '"'))
      return true;
    pos = end;
  }
  return false;
}

/// True if a Music Assistant active_queue id belongs to a sync group.
/// MA convention (implementation detail, not API contract): syncgroup queue
/// ids are prefixed "syncgroup_"; a standalone player's queue id is its own
/// player id. If MA ever renames the prefix this degrades fail-safe: the
/// veto in group_led_truth() simply stops firing (LEDs fall back to pure
/// membership — slower, never wrong-er).
inline bool queue_is_syncgroup(const std::string &queue_id) {
  return queue_id.rfind("syncgroup_", 0) == 0;
}

/// Hybrid LED truth for a channel-matrix button (member player, channel C):
///
///   LED = membership AND NOT actively-claimed-by-a-DIFFERENT-sync-group
///
/// `member_in_group`: the player appears in C's group_members (assignment
/// semantics — slow signal, the old channel reports departures lazily).
/// `member_queue`:    the player's own active_queue (fast signal — flips the
///                    moment audio moves).
/// `leader_queue`:    C's active_queue (its stable syncgroup queue id).
///
/// The veto fires only when the player is actively fed by a sync group that
/// is not C — that kills the "old channel re-lights on stale membership"
/// artifact using the fast signal. A standalone/idle player (own queue id, or
/// empty while unavailable) is never vetoed, so an assignment to an idle
/// channel still lights up. An unknown leader queue (empty, e.g. before the
/// boot-time subscription push) disables the veto rather than veto everything.
inline bool group_led_truth(bool member_in_group, const std::string &member_queue,
                            const std::string &leader_queue) {
  if (!member_in_group)
    return false;
  if (leader_queue.empty())
    return true;  // leader queue unknown yet: fall back to pure membership
  if (queue_is_syncgroup(member_queue) && member_queue != leader_queue)
    return false;  // actively claimed by a different channel
  return true;
}

}  // namespace midi
}  // namespace esphome
