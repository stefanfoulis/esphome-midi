#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace esphome::midi {

/// BCL (B-Control Language) layout this component programs into a BCF2000,
/// and the small pieces of protocol that go with it. Pure C++ so the layout
/// can be unit-tested on the host; the component wraps every line in a
/// Behringer SysEx frame (bcl_frame) and paces them to the surface.
///
/// The surface holds two memory presets:
///   P1 "HA Ctrl" on MIDI channel 1 — the full control surface, every key a
///      latching (toggleon) button whose LED mirrors a Home Assistant entity.
///   P2 "Lights"  on MIDI channel 2 — same elements and CC numbers, but the
///      two key rows are momentary (toggleoff: 127 on press, 0 on release),
///      so they drive actions rather than states.
/// Each preset announces itself when it is selected (see PRESET_ANNOUNCE_CC),
/// which is how the firmware learns which layout is live.

/// Memory preset the surface loads at power-on: 0 = whichever was active when
/// it was switched off (`.startup last`), 1..32 = that memory preset.
inline constexpr uint8_t STARTUP_PRESET_LAST = 0;

/// Highest memory preset a B-Control has.
inline constexpr uint8_t MAX_MEMORY_PRESET = 32;

/// Preset announcement. Every preset carries a LEARN output (`.tx`) of one
/// Control Change holding its own number, and `.request on`, so the surface
/// sends it on every preset selection — the PRESET buttons, a Program Change
/// and `$recall` alike (B-Control MIDI Implementation 1.2.9, §13.3 / §19.3).
/// Channel 16 is the component's out-of-band channel (the echo probe uses
/// CC 119 there), so an announcement can never collide with a mapped control.
inline constexpr uint8_t PRESET_ANNOUNCE_CC = 118;      // $76
inline constexpr uint8_t PRESET_ANNOUNCE_CHANNEL = 16;  // 1-16, wire value $BF

/// True for the Control Change the surface announces preset selections with.
/// `channel` is 0-based, as it comes off the wire.
inline bool is_preset_announcement(uint8_t channel, uint8_t controller) {
  return channel == PRESET_ANNOUNCE_CHANNEL - 1 && controller == PRESET_ANNOUNCE_CC;
}

/// The memory preset an announcement names (1..32), or 0 when the message is
/// not an announcement or carries a number no memory preset can have.
inline uint8_t preset_announcement(uint8_t channel, uint8_t controller, uint8_t value) {
  if (!is_preset_announcement(channel, controller))
    return 0;
  if (value < 1 || value > MAX_MEMORY_PRESET)
    return 0;
  return value;
}

namespace bcl {

/// One byte as BCL hex ("$01"), the notation the B-Control itself emits.
inline std::string hex_byte(uint8_t value) {
  static const char *const DIGITS = "0123456789ABCDEF";
  std::string out = "$";
  out += DIGITS[(value >> 4) & 0x0F];
  out += DIGITS[value & 0x0F];
  return out;
}

/// A button: latching (`toggleon` — press alternates 127 and 0, the LED holds
/// the state) or momentary (`toggleoff` — 127 on press, 0 on release).
inline void append_button(std::vector<std::string> &out, const std::string &channel, uint8_t button, uint8_t cc,
                          bool latching) {
  out.emplace_back("$button " + std::to_string(button));
  out.emplace_back("  .easypar CC " + channel + " " + std::to_string(cc) + " 127 0 " +
                   (latching ? "toggleon" : "toggleoff"));
  out.emplace_back("  .default 0");
}

/// One complete memory preset, ending in the `$store` that makes it permanent.
///
/// Every preset block is self-contained: a `$preset` statement resets all
/// preset settings (name, request, encoder groups, LEARN output), so settings
/// from an earlier block in the same chain do not carry over (§11.2). The dot
/// statements follow the order the B-Control itself dumps them in (§13):
/// name, snapshot, request, egroups, LEARN output, init. `.init` clears the
/// preset's elements only — it leaves the preset settings above it alone.
inline void append_preset(std::vector<std::string> &out, uint8_t slot, uint8_t channel, const char *name,
                          bool momentary_keys) {
  const std::string ch = std::to_string(channel);
  out.emplace_back("$preset");
  out.emplace_back(std::string("  .name '") + name + "'");
  out.emplace_back("  .snapshot off");
  out.emplace_back("  .request on");
  out.emplace_back("  .egroups 1");
  out.emplace_back("  .tx $BF $76 " + hex_byte(slot));
  out.emplace_back("  .init");
  // Faders 1-8 -> CC 1-8, absolute, motor on
  for (uint8_t n = 1; n <= 8; n++) {
    out.emplace_back("$fader " + std::to_string(n));
    out.emplace_back("  .easypar CC " + ch + " " + std::to_string(n) + " 0 127 absolute");
    out.emplace_back("  .motor on");
  }
  // Encoders 1-8 -> CC 11-18, absolute
  for (uint8_t n = 1; n <= 8; n++) {
    out.emplace_back("$encoder " + std::to_string(n));
    out.emplace_back("  .easypar CC " + ch + " " + std::to_string(10 + n) + " 0 127 absolute");
    out.emplace_back("  .showvalue on");
    out.emplace_back("  .mode bar/off");
  }
  // Encoder pushes (buttons 1-8) -> CC 51-58
  for (uint8_t n = 1; n <= 8; n++)
    append_button(out, ch, n, 50 + n, true);
  // Key rows 1+2 (buttons 33-48) -> CC 91-106; momentary in the P2 layout
  for (uint8_t n = 33; n <= 48; n++)
    append_button(out, ch, n, 58 + n, !momentary_keys);
  // Bottom-right user keys (buttons 49-52) -> CC 107-110
  for (uint8_t n = 49; n <= 52; n++)
    append_button(out, ch, n, 58 + n, true);
  // ENCODER GROUPS keys, freed as plain buttons by `.egroups 1` (§13.4)
  // (buttons 57-60) -> CC 111-114
  for (uint8_t n = 57; n <= 60; n++)
    append_button(out, ch, n, 54 + n, true);
  // Everything above only edits the temporary preset, which the surface drops
  // at power-off; storing it in a memory preset makes it permanent.
  out.emplace_back("$store " + std::to_string(slot));
}

}  // namespace bcl

/// `.startup`'s argument for a startup preset (0 = last used).
inline std::string bcl_startup_argument(uint8_t startup_preset) {
  return startup_preset == STARTUP_PRESET_LAST ? std::string("last") : std::to_string(startup_preset);
}

/// Memory preset a chain ends on for a given startup preset: the startup
/// preset itself when it names one, otherwise P1 — "last used" is only known
/// to the surface, so the upload picks a defined preset and lets it announce
/// itself.
inline uint8_t bcl_recall_preset(uint8_t startup_preset) {
  return (startup_preset >= 1 && startup_preset <= MAX_MEMORY_PRESET) ? startup_preset : 1;
}

/// The full chain: both memory presets, the power-on preset, and a recall so
/// the surface ends on a defined preset and announces it.
inline std::vector<std::string> bcl_layout_lines(uint8_t startup_preset) {
  std::vector<std::string> lines;
  lines.reserve(336);
  lines.emplace_back("$rev F1");
  bcl::append_preset(lines, 1, 1, "HA Ctrl", false);
  bcl::append_preset(lines, 2, 2, "Lights", true);
  // Global settings are not reset by $global, so this adds to them (§11.2).
  lines.emplace_back("$global");
  lines.emplace_back("  .startup " + bcl_startup_argument(startup_preset));
  lines.emplace_back("$recall " + std::to_string(bcl_recall_preset(startup_preset)));
  lines.emplace_back("$end");
  return lines;
}

/// Chain that switches the surface to a memory preset.
inline std::vector<std::string> bcl_recall_lines(uint8_t preset) {
  return {"$rev F1", "$recall " + std::to_string(preset), "$end"};
}

/// Chain that sets the power-on preset without touching anything else.
inline std::vector<std::string> bcl_startup_lines(uint8_t startup_preset) {
  return {"$rev F1", "$global", "  .startup " + bcl_startup_argument(startup_preset), "$end"};
}

/// SysEx payload carrying one BCL line, without the enclosing $F0/$F7:
/// 00 20 32 (Behringer) 7F (any device) 14 (BCF2000) 20 (BCL) idxMSB idxLSB
/// followed by the line's ASCII. The index is 14-bit, so a chain may be
/// longer than 128 lines.
inline std::vector<uint8_t> bcl_frame(uint16_t idx, const std::string &text) {
  std::vector<uint8_t> frame = {0x00,
                                0x20,
                                0x32,
                                0x7F,
                                0x14,
                                0x20,
                                static_cast<uint8_t>((idx >> 7) & 0x7F),
                                static_cast<uint8_t>(idx & 0x7F)};
  frame.insert(frame.end(), text.begin(), text.end());
  return frame;
}

}  // namespace esphome::midi
