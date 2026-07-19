# Surface ↔ HA sync — approaches compared (decision index)

Purpose: one-glance comparison of the ways to keep control surfaces/indicators in sync with shared
HA entities, plus the evidence behind the recommendation. Deeper docs:
`surface-sync-direct.md` (the "#2 direct" approach + `ha_sync`),
`sync-approach-1-custom-integration.md` (the "#1 central HA logic" approach), and
`bcf2000-snapshot-resync.md` (motorized-fader firmware module: local-authority + reconcile).

## Deciding evidence (measured live on `midi2`, ESP32-C6 + BCF2000)

| Path | Rate | Drops |
|---|---|---|
| HA **automation engine** (mirror under load) | ~6-12 / s | — |
| HA → ESP (`number.set_value`) | ~58 / s | 0 / 100 |
| ESP → HA (`homeassistant.action`) | ~59 / s | 0 / 300 |

A live surface needs ~**18-30/s**. The ESPHome **API clears that 2-3×, both directions**; the
**only** thing that didn't was the **HA automation engine** (per-run template/condition/`for_each`
overhead × ~18 triggers/s). ⇒ The fix is "get the sync off the automation engine," not "find a
faster transport." Both #1 and #2 do that.

## Approaches

| # | Approach | Where logic runs | Throughput vs ~18-30/s need | Multi-controller mesh | Per-device config | Custom code | Prereqs |
|---|---|---|---|---|---|---|---|
| 0 | **HA automations** (status quo) | HA automation engine | ❌ ~6-12/s, starves under load | yes (via entity) | none | none | none |
| 6 | **Lean HA automation** | HA engine, templates stripped + batched write | 🟡 better, unproven it fully clears 18/s | yes | none | none | none |
| 1 | **Custom HA integration** | HA Python (event listener → `async_set_value`) | ✅ near API ceiling | ✅ central, sees all entities | none | a Python HA component (build+maintain) | install (HACS/custom_components) |
| 2a | **ESP-direct, YAML packages** | ESP firmware (native `homeassistant.action` + import sensor) | ✅ ~58-59/s | ✅ each ESP follows+commands the entity | ~1 include / mapping (grows) | none (stock pieces) | per-device `allow_service_calls` toggle |
| 2b | **ESP-direct, `ha_sync` component** | ESP firmware, generic decorator | ✅ ~58-59/s | ✅ same, + works on any sensor/number | ~1 list entry / mapping | one small reusable component (once) | per-device toggle |
| 3 | **Firmware local mirror** | ESP firmware (within one controller) | ✅ instant | ❌ same-controller only | component config | component | none |
| 5 | **MQTT shared value** | MQTT broker pub/sub | ✅ fast | ✅ decoupled | topic config / device | ESP MQTT logic + HA bridge | MQTT broker |

### Cross-cutting axes (not standalone approaches)
- **#4 Canonical = the entity vs a fast `input_number` helper.** Default: the light/media_player
  *is* the truth (everyone, incl. the UI, sees the same slightly-laggy state — fine). Only introduce
  a helper as the hub if you need tighter-than-bulb cross-device sync, at the cost of bridging
  helper↔light. Pairs with any transport.
- **Input type: relative (encoder) vs absolute (fader).** Relative = stateless, no loop guard, no
  resync. Absolute = guard + (motorized) snapshot resync. See `surface-sync-direct.md` §4.

## Per-approach notes (loop avoidance · iteration · verdict)

- **0 — automations:** loop avoidance via `parent_id` gymnastics; no flash. *The thing we're
  replacing — can't sustain live sync.*
- **6 — lean automation:** same `parent_id` guard; no flash. *Cheap interim / theory-confirmation;
  may still be marginal under heavy/multi-surface load.*
- **1 — custom integration:** central arbitration possible; no flash, central edits. *Best when
  mappings need **groups or transforms** (one control → many entities, curves) or central no-flash
  management. Cost: build/own a component.*
- **2a — ESP packages:** ground-truth loop avoidance on the ESP (encoder needs none; fader uses a
  fragile YAML flag); reflash to change. *Lean and native; great for few/stable mappings, especially
  encoders.*
- **2b — `ha_sync` component:** robust guard in C++; reflash for behavior, YAML for values. *The
  robust generalization — one component, works on any platform's sensor/number. Best ESP-side option
  for a growing fleet. Check HACS for an existing bridge first.*
- **3 — firmware local mirror:** instant, no HA; *only a sub-feature for co-located surfaces — and
  co-located duplicates are rare, so not a standalone answer.*
- **5 — MQTT:** *unnecessary on throughput grounds (the API already suffices) and adds a broker
  dependency. Only if you specifically want HA-independence.*

## Recommendation

**HA is the unavoidable hub** (Zigbee/UI/app/automations all live there), and the API is fast — so:

**Invariant — all approaches:** the motorized-fader **local-authority + reconcile** logic lives in
**firmware** (only the device knows whether a hand is on it; HA can only infer). #1/#2 governs only
the value-sync layer *above* it; the fader is the same `IDLE↔ACTIVE` firmware module either way. See
`bcf2000-snapshot-resync.md`.

1. **Default: #2 direct** (native ESPHome follow + command). Composes with the whole heterogeneous
   mesh for free (followers track the *entity*, not the source), and the ESP has ground truth for
   loop avoidance.
   - **Non-MIDI encoder devices** (separate, host-driven LED ring) → Level **2a** relative packages
     (trivial, stateless).
   - **BCF2000 encoders** → **absolute** model ("fader without a motor"): ring can't be cleanly
     decoupled in relative mode (see `surface-sync-direct.md` §4). Absolute + loop guard, but no
     motor ⇒ no snapshot/read-before-correct.
   - **Motorized MIDI fader / growing fleet →** Level **2b** `ha_sync` component (robust guard);
     add the `on_device_value` trigger + snapshot resync only where the motor demands it.
2. **Reach for #1 (custom integration)** only when mappings grow **groups/transforms** or you want
   central, no-flash management across many entities.
3. **Skip** #5 (MQTT) and standalone #3 (local mirror); use #4 (helper-as-canonical) only if
   bulb-lag cross-device sync ever proves too loose.
4. **#6 (lean automation)** is a fine *quick check* on real hardware before committing to firmware
   work, but it inherits the engine's ceiling.

## Status

**Part 2 implemented (2026-06-30): approach #2 (ESP-direct), in the variant between 2a and 2b** —
the sync logic lives in reviewed C++ (`SyncEngine` + a `sync:` block on the `midi` number), not in
a generic `ha_sync` decorator (the 2b extraction is still a later, optional refactor). The 3 HA
mirror automations (approach 0) were removed; Fader 1 + Knob G1.1 now follow+command
`light.office_ceiling_2_office_ceiling_light` on-device. The motorized-fader snapshot reconcile
(Phase D, `bcf2000-snapshot-resync.md`) remains designed-only (unconfirmed SysEx byte). The manual
"Resync Surface" button stays as the fallback. See the "Part 2" status block in `plan.md`.
