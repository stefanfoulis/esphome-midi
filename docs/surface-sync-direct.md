# Direct ESPHome ↔ HA surface sync (approach "#2") — design & pickup notes

Status: **implemented (2026-06-30) as approach #2 in the `midi` component** (`SyncEngine` +
`sync:` block on the `midi` number — between the 2a packages and the 2b generic decorator: the
guard/scale/throttle/state-machine logic is in reviewed C++, but attached to the `midi` number
specifically, not a standalone `ha_sync`). §5's YAML packages and §8's generic `ha_sync` remain
the not-yet-built alternatives. The motorized-fader read-before-correct (next file) is still
designed-only. See the "Part 2" status block in `plan.md` for the exact surface built.

Related: `bcf2000-snapshot-resync.md` (the motorized-fader read-before-correct enhancement).

---

## 1. Goal

Keep many heterogeneous control surfaces / indicators in sync with shared HA entities (lights,
volumes, …), live, with no fighting and no freezes — across multiple controllers in different
locations. A surface moves → the target updates and every *other* surface/indicator reflects it.

## 2. Why this approach (context + measurements)

**The mesh is heterogeneous and HA is already the hub.** Participants that change/show a value:
MIDI surfaces (our `midi` component), other ESPHome devices (encoders/LEDs/displays, non-MIDI),
zigbee2mqtt devices (via switch_manager / automations), and the HA Web UI + mobile app. They all
already read/write **HA entity state** — so HA is the unavoidable, natural hub.

**Measured bottleneck (this is the deciding evidence):**

| Path | Rate | Drops |
|---|---|---|
| HA automation engine (the old mirror, under load) | ~6-12/s | — |
| HA → ESP (`number.set_value`) | ~58/s | none (100/100) |
| ESP → HA (`homeassistant.action`) | ~59/s | none (300/300) |

The ESPHome API sustains ~58-59/s **both directions** — 2-3× what a live surface needs (~18-30/s).
The *only* thing that couldn't keep up was the **HA automation engine** (per-run template/
condition/`for_each` overhead × ~18 triggers/s). So: move the sync logic **off** the automation
engine. Both "#1 custom HA integration" and "#2 ESP-direct" do that; we lean **#2** because it uses
**native ESPHome pieces**, the ESP has **ground-truth** about which surface the hand is on (cleanest
loop avoidance), and it composes with the whole mesh for free (followers track the *entity*, not the
source). Reserve **#1** only for mappings that need **groups or transforms** (one control → many
entities, curves), where central logic actually pays off.

## 3. Architecture: everyone follows + commands the canonical entity

The source of truth is the **entity itself** (the light / media_player). Every participant
**commands** it and **follows** it. A follower tracks the entity, not who moved it — so Zigbee,
the app, an automation, and a MIDI fader are indistinguishable to everyone else.

```mermaid
graph TD
  L[Canonical HA entity<br/>light / media_player]
  M[MIDI ESP] -->|command| L
  L -->|follow| M
  E[other ESPHome<br/>encoder/LED/display] -->|command| L
  L -->|follow| E
  Z[zigbee2mqtt / automations] -->|command| L
  L -->|follow| Z
  U[Web UI + mobile app] -->|command| L
  L -->|follow| U
```

- **Free (native HA):** zigbee2mqtt, switch_manager, automations, Web UI, mobile app. They change
  the entity; every follower reflects it. Nothing to build.
- **Needs glue:** ESPHome devices — each must *follow* the entity (import sensor → indicator) and
  *command* it (`homeassistant.action`). That glue is this doc.

## 4. Two models, split by INPUT type (not by device)

The split is driven by whether input and indicator are the **same physical element**:

- **Relative (encoder + separate LED/display): diff model — the clean case.**
  The encoder is a stateless relative emitter; the indicator is a separate follower. Because they
  are different elements, the command path (encoder → entity) and follow path (entity → indicator)
  **never form a loop**. Result: **no loop guard, no resync/heartbeat, stateless device.** Emit
  deltas via native relative services (`light.turn_on brightness_step_pct: ±n`, or
  `media_player.volume_up/down`); HA does the absolute math; the indicator follows truth.

- **Absolute (fader / pot / motorized fader): absolute model — the heavy case.**
  The element is *both* input and indicator (its position commands **and** displays the value).
  That coupling forces a **loop guard** (don't re-command on a follow-write). A **motorized** fader
  additionally needs **read-before-correct** to avoid audible motor hunting — see
  `bcf2000-snapshot-resync.md`.

| | Relative (encoder) | Absolute (fader) |
|---|---|---|
| Loop guard | none | required |
| Resync / heartbeat | none (stateless) | needed for motor (snapshot read-back) |
| Multi-controller | deltas compose additively | last-write-wins |
| HA service | `brightness_step_pct` / `volume_up/down` | `light.turn_on brightness=…` |

> **BCF2000 encoders → use the _absolute_ model, not relative.** Research (B-Control MIDI Impl 1.2.9
> + community) found: relative *output* is programmable (`.easypar … relative1`), **but** the LED
> ring can't be cleanly decoupled — the ring is driven by the encoder's *own* CC (not a separate
> element), and in relative mode an incoming value is likely treated as a *delta*, not an absolute
> ring-set; driving the ring externally is reported as fiddly even with `.deadtime 0`. So the
> "stateless encoder + pure-follower ring" benefit does **not** hold on the BCF. Treat a BCF encoder
> as **"a fader without a motor"**: absolute + loop guard, ring-set via incoming CC (works today in
> `bcl_upload.py`). It is *lighter* than the fader — **no motor ⇒ no snapshot, no read-before-correct,
> no hunting** (re-writing the LED ring is silent); the `IDLE↔ACTIVE` gate is optional (only to stop
> the ring jumping mid-turn). The relative/diff model above stays the right choice for **non-MIDI**
> devices with a genuinely separate, host-driven ring (native GPIO `rotary_encoder`).
> Definitive ~5-min check on the unit: program one encoder `relative1` + `.deadtime 0`, send its CC
> an absolute value from HA, and watch whether the ring honors it (what we'd want) or treats it as a
> delta.

## 5. Reusable package approach (Level 1 — no custom code)

Nothing below is MIDI-specific; it uses stock base hooks, so the same packages drop onto a stock
`rotary_encoder` sensor, an `adc` sensor, a `template` number, our `midi` number, etc. You only
pick the variant by **input type**.

### `surface_sync_relative.yaml` (encoder + indicator; stateless, no guard)

```yaml
# vars: id, entity, pin_a, pin_b, step_pct
sensor:
  - platform: rotary_encoder
    id: ${id}_enc
    pin_a: ${pin_a}
    pin_b: ${pin_b}
    on_clockwise:
      - homeassistant.action:
          action: light.turn_on
          data: { entity_id: ${entity}, brightness_step_pct: "${step_pct}", transition: "0" }
    on_anticlockwise:
      - homeassistant.action:
          action: light.turn_on
          data: { entity_id: ${entity}, brightness_step_pct: "-${step_pct}", transition: "0" }

  # live value for THIS device's indicator (LED ring/display reads sensor.${id}_level, 0-100%)
  - platform: homeassistant
    id: ${id}_level
    entity_id: ${entity}
    attribute: brightness
    filters:
      - lambda: "return x * 100.0 / 255.0;"
```

### `surface_sync_absolute.yaml` (motorized MIDI fader; follow + guarded command)

```yaml
# vars: id, name, cc, midi_id, entity, midi_max(127), bri_max(255)
globals:
  - id: ${id}_following          # true only while applying a follow-write
    type: bool
    initial_value: "false"

number:
  - platform: midi
    id: ${id}
    name: "${name}"
    midi_id: ${midi_id}
    control_change: ${cc}
    channel: 1
    on_value:
      - if:
          condition: { lambda: "return !id(${id}_following);" }   # skip follow-writes
          then:
            - homeassistant.action:
                action: light.turn_on
                data:
                  entity_id: ${entity}
                  brightness: !lambda "return (int)(x * ${bri_max} / ${midi_max});"
                  transition: "0"

sensor:
  - platform: homeassistant
    id: ${id}_bri
    entity_id: ${entity}
    attribute: brightness
    on_value:
      - lambda: "id(${id}_following) = true;"
      - number.set: { id: ${id}, value: !lambda "return x * ${midi_max} / ${bri_max};" }
      - lambda: "id(${id}_following) = false;"
```

### Per-device instantiation (the whole wiring)

```yaml
packages:
  bedroom_dimmer: !include { file: surface_sync_relative.yaml,
    vars: { id: bed_dim, entity: light.bedroom, pin_a: GPIO4, pin_b: GPIO5, step_pct: "5" } }
  desk_dimmer: !include { file: surface_sync_relative.yaml,
    vars: { id: desk_dim, entity: light.desk, pin_a: GPIO6, pin_b: GPIO7, step_pct: "5" } }
  fader1_office: !include { file: surface_sync_absolute.yaml,
    vars: { id: fader_1, name: "Fader 1", cc: "1", midi_id: midi_bus,
            entity: light.office_ceiling_2, midi_max: "127", bri_max: "255" } }
```

(The display/LED *rendering* — reading `sensor.bed_dim_level` — stays in the device's own config; it
is genuinely device-specific.)

### What it buys

| | hand-rolled per mapping | via package |
|---|---|---|
| Encoder + indicator | ~15-20 lines | 1 include, ~4 vars |
| Motorized fader | ~20-25 lines + global + guard | 1 include, ~6 vars |
| One-time | — | the two package files, reviewed once |

For the fleet, host the packages in a **git repo** and have devices reference them by `url`/`ref`;
use `!extend` for per-device tweaks of a shared base.

## 6. Prerequisites & per-device cost

- **One manual toggle per device:** ESPHome integration → device → Configure →
  **"Allow the device to perform Home Assistant actions"** (`allow_service_calls`). Off by default;
  without it HA silently rejects every `homeassistant.action` (confirmed: 600 calls rejected with
  *"…enable this functionality in the options flow"*). There is no exposed API for this — it's a
  one-time UI toggle per controller.
- **Reflash to change behavior.** Mapping *values* are YAML, but logic changes need a recompile —
  unlike #1 (central, no flash).

## 7. Caveats

- **Relative/encoder: none.** No guard, no resync, stateless. Standardize on this for the
  non-motorized fleet.
- **Absolute guard fragility:** the `${id}_following` flag relies on `number.set` → `on_value`
  firing **synchronously**. It works but is the brittle bit. The clean fix is a small
  **`on_device_value` trigger** in the `midi` component that fires only on physical MIDI
  (`handle_message`), never on HA-driven `control()` — that deletes the globals/flag dance.
- **±1 motor nudge:** the follow-write round-trips through 127↔255 rounding and can nudge the motor
  ±1. The snapshot **read-before-correct** removes even that (see `bcf2000-snapshot-resync.md`).
- **Lost diff = small offset** (a dropped relative step doesn't self-heal like an absolute push).
  Acceptable for hand-driven controls — the user watches the follower and turns a bit more; **not**
  for headless automation.
- **Confirm once:** `brightness_step_pct` behavior on an *off* light (does it turn on?), and
  saturation at 0/255.

---

## 8. (Optional upgrade) `ha_sync` — a generic decorator component

A single small custom component that **attaches the sync behavior to *any existing*
`sensor`/`number`**, regardless of platform (stock or our `midi`). It's the robust generalization of
the Level-1 packages: same behavior, but the guard/delta logic lives in reviewed C++ instead of
fragile YAML, and per-mapping config is one list entry.

### Target config

```yaml
ha_sync:
  - source: dim_enc          # any stock rotary_encoder sensor
    entity: light.bedroom
    mode: relative
    step_pct: 5
  - source: fader_1          # any number (midi, template, …)
    entity: light.office_ceiling_2
    mode: absolute
    source_range: [0, 127]   # -> brightness 0-255
```

### Why it's feasible (the ESPHome primitives — all exist)

- **Reference any entity by id:** `cv.use_id(sensor.Sensor)` / `cv.use_id(number.Number)` in the
  schema → `await cg.get_variable(conf[CONF_SOURCE])` in `to_code`.
- **React to input:** `obj->add_on_state_callback([](float x){ … })` (both `Sensor` and `Number`
  expose it).
- **Drive HA:** send a Home Assistant service call from C++ (the same path `homeassistant.action`
  compiles to).
- **Follow HA:** `api::global_api_server->subscribe_home_assistant_state(entity, attr, cb)` (exactly
  what the `homeassistant` sensor uses).
- **Set the surface back:** `number->make_call().set_value(...).perform()`.

### Key advantage

The **loop guard lives in the component** — it sets a private `following_` flag around its own
follow-write and ignores that in the command callback. Robust by construction; no synchronous-
`on_value` assumption, no per-device globals.

### Per-type nuance

- **Number** (bidirectional — fader/template): full follow **and** command + guard. Entity is both
  input and indicator.
- **Sensor** (read-only — encoder/ADC): **command only** (can't write a sensor). The bridge also
  tracks `last` to emit **deltas** in C++ (a `rotary_encoder` reports a cumulative count). The
  indicator is a separate output the device renders; the bridge can expose the followed value but
  cannot "set" the encoder.

### Trade-offs

| | Package (§5) | `ha_sync` component |
|---|---|---|
| Custom code | none | one small component, once |
| Per-mapping config | 1 include + vars | 1 list entry |
| Loop guard | fragile YAML flag | robust C++ |
| Encoder delta tracking | YAML/lambda | clean C++ |
| Works on stock platforms | yes | yes |
| Change behavior | edit YAML | recompile |

### Before building

- Still needs the per-device `allow_service_calls` toggle.
- **Check the community/HACS first** — a generic "HA entity ↔ ESPHome entity" bridge may already
  exist; don't reinvent it.
- Confirm the exact C++ service-call API for the installed ESPHome version (stable, but helper names
  move occasionally).

---

## 9. Open items / pickup checklist

- [ ] Decide #2 vs #1 (this doc assumes #2; #1 only if group/transform mappings appear).
- [ ] Confirm `brightness_step_pct` on an off light + 0/255 saturation.
- [ ] Level 1 first (packages) to validate end-to-end on real hardware, OR jump to `ha_sync`.
- [ ] If absolute/MIDI: add the `on_device_value` trigger to the `midi` component to kill the
      fragile flag.
- [ ] If motorized drift proves real: implement the snapshot read-before-correct
      (`bcf2000-snapshot-resync.md`).
- [ ] Enable `allow_service_calls` on each controller; document it in the device's README.
- [ ] (Fleet) move packages to a git source; use `!extend` for per-device tweaks.

## 10. References

- `bcf2000-snapshot-resync.md` — silent motorized-fader read-before-correct.
- Measurements were taken live on `midi2` (ESP32-C6, BCF2000) during this session: automation-engine
  ~6-12/s vs API ~58-59/s both directions, zero drops.
- ESPHome: `packages`/`!include` + `vars`, `substitutions`, anchors/`<<:`, `!extend`/`!remove`,
  git packages; `homeassistant.action`; `homeassistant` platform sensor; `add_on_state_callback`;
  `subscribe_home_assistant_state`; `Number::make_call()`.
