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

}  // namespace midi
}  // namespace esphome
