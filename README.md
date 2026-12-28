# esphome-midi

An ESPHome external component that connects MIDI control surfaces to Home
Assistant over a UART MIDI port (5-pin DIN, 31250 baud), with MIDI in and out.
Built for a Behringer BCF2000 on a Seeed Studio XIAO ESP32-C6 (ESP-IDF); wiring in
[`docs/hardware-wiring.md`](docs/hardware-wiring.md). `examples/midi2.yaml` is a
complete device config.

## Using the component

Reference a released version (git tag) from the device config:

```yaml
external_components:
  - source: github://stefanfoulis/esphome-midi@v0.1.0
    components: [midi]
```

The `@…` ref selects what gets built. A tag is a fixed version, so ESPHome's
default daily `refresh` is fine. A branch (`@main`) moves; add `refresh: 0s` to
fetch it on every build.

## Developing

```sh
uv run esphome compile examples/midi2.yaml   # builds against ./components
uv run esphome run examples/midi2.yaml       # build and flash (OTA or USB)
cd tests && cmake -B build && cmake --build build && ctest --test-dir build
```

`examples/secrets.yaml` (gitignored) needs `wifi_ssid`, `wifi_password` and
`midi2_encryption_key`.

## HA value sync (`sync:` on a `midi` number)

A `midi` `number` (fader/encoder) can **command and follow** a Home Assistant
light directly on-device — no HA automations. Add a `sync:` block:

```yaml
number:
  - platform: midi
    midi_id: midi_bus
    name: "Fader 1"
    control_change: 1
    channel: 1
    sync:
      entity_id: light.office_ceiling_2_office_ceiling_light
      attribute: brightness        # followed attr (default: brightness)
      target_range: [0, 255]       # entity-domain range (brightness 0-255)
      # source_range: [0, 127]     # defaults to the number's min/max
      command_throttle: 100ms      # max command rate, surface -> light
      active_timeout: 300ms        # quiet window before reconcile on release
      # settle_timeout: 500ms      # wait after our last command before reconcile
      # reconcile_threshold: 1     # min source-units divergence to re-drive
      # on_off: true               # default: true for brightness, else false
```

Behaviour: physical move / UI drag → `light.turn_on brightness=…`
(value 0 → `light.turn_off`); external light change → the motor/LED ring is
re-asserted, but **gated while you are moving the surface** and reconciled when
it goes quiet. Reconcile is causal: it waits for state echoes of our own
commands (freshness + recent-command matching), so laggy entities (MA volume)
never yank the surface back. Two surfaces mapped to the same light stay
mirrored through the light (the entity is the single source of truth).

**Color temperature ("warmth") knobs:** follow/command `color_temp_kelvin` with
an **inverted** `target_range` so knob-up = warmer (kelvin down). With
`on_off: false` (the default for non-brightness attributes) the knob never
turns the light off at 0 and **holds its position while the light is off**;
turning it while off switches the light on at that warmth (same as the HA UI
color-temp slider):

```yaml
    sync:
      entity_id: light.office_ceiling_2_office_ceiling_light
      attribute: color_temp_kelvin
      target_range: [6959, 2758]   # inverted: 0 = coolest, 127 = warmest
```

**Media player volume faders:** point `sync:` at a `media_player` entity — the
domain switches the sync kind automatically: command becomes
`media_player.volume_set` (float 0–1), follow tracks `volume_level`, defaults
become `attribute: volume_level` + `target_range: [0, 1]`, and there are no
on/off semantics (fader at 0 = volume 0, not off). While a player is
off/unavailable the attribute is absent and the fader simply holds position:

```yaml
    sync:
      entity_id: media_player.voice_kitchen   # a Music Assistant player
      command_throttle: 100ms
      active_timeout: 300ms
```

**Buttons (`switch` platform, light form):** a `sync:` block binds a button to
a light — press → `light.turn_on`/`turn_off`, and the light's state drives the
LED (and the BCF `toggleon` button's internal state, so the next press always
sends the correct desired state):

```yaml
switch:
  - platform: midi
    midi_id: midi_bus
    name: "Push G1.1"
    control_change: 51
    channel: 1
    sync:
      entity_id: light.office_ceiling_2_office_ceiling_light
```

**Options (`switch` platform, option form):** bind a button to one option of
an `input_select`/`select` entity — a row of buttons becomes a radio group.
Press = `select_option` (any press, also on the already lit button, since
re-selecting the active option is harmless); LED = the entity's state equals
the option. Because re-selecting the active option changes nothing in HA,
the firmware re-asserts the last known state to the LED ~1 s after each press,
so a press that changed nothing cannot leave the LED wrong. Turning the switch
on in HA selects the option; turning it off does nothing (an option cannot be
deselected) beyond restoring the LED:

```yaml
switch:
  - platform: midi
    midi_id: midi_bus
    name: "P2 Dashboard Rooms"
    control_change: 113
    channel: 2
    sync:
      entity_id: input_select.screens_2_content
      option: "Rooms"
```

**Channel matrix (`switch` platform, group form):** bind a button to a
(player, channel) pair, where the channel is a Music Assistant group player.
Press = assign the player to that channel (firmware sends `unjoin`, then
`join` ~500 ms later so a channel switch is a clean move); pressing the lit
button = unassign (`unjoin`). LED = **hybrid truth**: the player appears in
the channel's `group_members` (assignment, MA reports departures lazily)
AND is not actively claimed by a *different* sync group (the player's own
`active_queue` — a fast signal that flips the moment audio moves — vetoes
stale membership; queue ids prefixed `syncgroup_` are MA's convention, and
if that ever changes the veto degrades fail-safe to pure membership). Both
rows converge from MA truth with no cross-button logic. LED feedback + robustness under rapid presses:

- **pending blink:** from press until the change is confirmed, the pressed
  button's LED blinks at ~2 Hz; it goes solid as soon as the channel's
  `group_members` echo matches the intent (or at the 2 s truth re-assert).
  Blink = in flight, solid = confirmed truth. While blinking, a press means
  "invert my intent" (the raw toggle value is meaningless mid-flight);
- **optimistic cross-row clear:** pressing a row immediately darkens the other
  row's LED for that player (with its own 2 s truth re-assert as safety net),
  instead of waiting 1-2 s for MA's state echo;
- any press for a player cancels every other button's deferred join for that
  player (last press wins — at most one join in flight per player);
- ~2 s after every press the firmware force-writes the membership truth to
  the LED, so a press whose command changed nothing (cancelled or MA-rejected)
  can never leave a stale LED. The assert is causal: only truth received
  AFTER the press is asserted — if MA's echo is still in flight at the
  deadline, the assert re-arms once (blink continues) instead of flipping the
  LED backwards with pre-press state.

`resume_on_join: true` additionally wakes a paused channel after joining —
MA pauses a group when its last member leaves, so "tuning in" resumes it.

```yaml
switch:
  - platform: midi
    midi_id: midi_bus
    name: "Button R1.1"      # row 1 = Channel 1, column 1 = Diningroom
    control_change: 91
    channel: 1
    sync:
      group_leader: media_player.channel_1
      group_member: media_player.voice_kitchen
      resume_on_join: true
```

NOTE: keep the channel syncgroups in MA **without fixed default members**
(Music Assistant → Settings → Players) — a fixed member always shows in
`group_members`, so its LED would stay lit even after moving the player away.
For true "radio channel" behaviour (stream keeps playing while no room is
tuned in), add a permanent DUMMY member per channel that has no audio output
(e.g. a headless `squeezelite -o null` instance on the MA host) — it has no
matrix button, so it does not affect the LEDs.

**Per-device prerequisite (one-time, manual):** Settings → Devices & Services →
ESPHome → the device → Configure → **"Allow the device to perform Home
Assistant actions"** (`allow_service_calls`). Without it HA silently rejects the
service calls. The `sync:` block requires the `api:` component (validated at
compile time).

Scope: light entities (on/off + brightness + color temp), media_player volume,
MA channel-group assignment, and input_select/select options. The pure sync
logic (`SyncEngine`, `group_membership.h`) and the surface layout
(`bcl_layout.h`) are host-unit-tested in `tests/`. See `plan.md` ("Part 2")
and `docs/` for the full design and the deferred motorized-fader snapshot
reconcile (Phase D).

## Memory presets (two layouts)

**Program BCF2000** (the `button` in the example config) writes **two memory
presets** to the surface, plus its power-on behaviour:

| | P1 "HA Ctrl" | P2 "Lights" |
|---|---|---|
| MIDI channel | 1 | 2 |
| Faders 1-8 | CC 1-8, motorized | CC 1-8, motorized |
| Encoders 1-8 | CC 11-18 | CC 11-18 |
| Encoder pushes | CC 51-58, latching | CC 51-58, latching |
| Key rows 1+2 | CC 91-106, latching | CC 91-106, **momentary** |
| User keys (bottom right) | CC 107-110, latching | CC 107-110, latching |
| ENCODER GROUPS keys | CC 111-114, latching | CC 111-114, latching |

Both layouts have the same elements on the same CC numbers; the MIDI channel
is what tells them apart, so a P2 entity is an ordinary `midi` number/switch
with `channel: 2`. Latching keys (`toggleon`) hold a state and their LED
mirrors a Home Assistant entity; P2's momentary keys (`toggleoff`) send 127 on
press and 0 on release, which suits `on_turn_on:` actions rather than states.

Switch layouts with the surface's **PRESET** buttons, or from Home Assistant
with an `active_preset` select (below). Every preset announces itself —
**CC 118 on channel 16**, value = preset number — whenever it is selected, so
the firmware always knows which layout is live. On each switch it pushes every
entity's state back to the surface, because a memory preset stores no element
values: the faders still stand where the previous layout left them.

The surface's **power-on preset** is part of the upload (`last used` by
default, or a fixed preset — see `startup_preset` below). Until the surface
announces a preset, the active layout is unknown: the firmware learns it from
the first announcement, not from a guess.

Programming the surface takes about ten seconds (both presets, ~325 BCL
lines) and input from the surface is ignored for the duration. Preset and
power-on changes are short chains; while a chain is being sent, another one is
refused with a warning rather than queued — a chain carries the surface's
whole state, so two of them must not interleave.

## Preset selects (`select` platform)

```yaml
select:
  - platform: midi
    midi_id: midi_bus
    type: active_preset           # options[i] = memory preset i+1
    name: "Active Preset"
    options: ["Media & Lights", "Lights"]
  - platform: midi
    midi_id: midi_bus
    type: startup_preset          # options[0] = last used, options[i] = preset i
    name: "Startup Preset"
    options: ["Last used", "Media & Lights", "Lights"]
```

- `active_preset`: picking an option switches the surface to that memory
  preset. The state is **not optimistic** — it follows the surface's
  announcement, so using the surface's own PRESET buttons moves it too, and it
  stays empty until the surface has announced a preset. Up to 32 options, one
  per memory preset.
- `startup_preset`: the layout the surface comes up in after a power cycle.
  The first option means "whichever was active when it was switched off"
  (the surface's own default), every further option is memory preset 1, 2, …
  A change is written to the surface right away when it is connected, and it
  is part of every full upload. The value is restored across reboots of the
  ESP (the surface keeps the setting itself, so a reboot never rewrites it).
  At least two options.

## Binary sensors (`binary_sensor` platform)

```yaml
binary_sensor:
  - platform: midi
    midi_id: midi_bus
    type: connection     # default
    name: "MIDI Connected"
  - platform: midi
    midi_id: midi_bus
    type: note
    note: 36
    name: "Pad 1"
  - platform: midi
    midi_id: midi_bus
    type: control_change
    control_change: 65
    name: "Footswitch"
  - platform: midi
    midi_id: midi_bus
    type: echo
    name: "MIDI Echo"
  - platform: midi
    midi_id: midi_bus
    type: actions_blocked
    name: "HA Actions Blocked"
```

- `connection` (default): on while active sensing (0xFE) is being received
  within `active_sensing_timeout`.
- `note`: on for Note On with velocity > 0, off for Note Off or a Note On with
  velocity 0.
- `control_change`: on while the matching CC's value is >= 64 (handles a
  momentary 127/0 button such as an encoder push).
- `echo`: on while the device detects its own MIDI output looping back on its
  input — a BCF2000/BCR2000 global merge mode (S-1..S-3), a MIDI thru box, or
  wiring crosstalk all cause this. Detection is active, not mode-guessing: the
  device periodically sends an otherwise-unused probe CC and watches for it to
  come back. Defaults to `device_class: problem`.

  **While `echo` is on, all output to the surface (CC/note/program
  change/SysEx, including BCL programming) is muted** — every value from HA
  would otherwise bounce straight back as if the user moved the control,
  flooding the API and crashing the device. Output resumes automatically, with
  a full `resync()`, once two consecutive probes come back clean. On a
  BCF2000/BCR2000 the fix is to leave global mode S-4 (merge off) and wire
  only MIDI OUT A back to the device's MIDI IN.
- `actions_blocked`: on while Home Assistant is found to be rejecting this
  device's Home Assistant actions — the per-device "Allow the device to
  perform Home Assistant actions" option (Settings → Devices & services →
  ESPHome → the device → Configure) is off. HA otherwise drops every action
  from a `sync:` entity silently (it only logs an error and files a Repair
  issue on its side), so without this sensor the surface just looks dead.
  Detection needs at least one `sync:` entity (number/switch) configured, and
  only starts once one of them has sent its first action to HA; it then
  re-checks on every reconnect and, while blocked, about once an hour.
  Defaults to `device_class: problem`.

  Fix: turn the option on for this device and reload/restart it, or remove
  `sync:` from every entity if HA control was never intended.
