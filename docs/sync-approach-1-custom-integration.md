# Central HA sync logic ("approach #1") — design & pickup notes

Status: **designed, not implemented.** Captures the idea, how it works, and trade-offs so we can
pick it up if we choose it. No live changes were made for this.

Companion docs: `sync-approaches-overview.md` (decision index), `surface-sync-direct.md`
(approach #2, ESP-direct), `bcf2000-snapshot-resync.md` (motorized-fader read-before-correct).

---

## 1. Goal (same as #2)

Keep many heterogeneous control surfaces / indicators in sync with shared HA entities (lights,
volumes, …), live, no fighting, no freezes — across controllers in different locations.

## 2. The core idea

Put the sync logic in **one central place inside Home Assistant**, written in **Python**, that:
- **listens** to state changes of the entities it cares about (surfaces + targets),
- **computes** the desired follow-on writes (scaling, grouping, transforms), and
- **commands** them by calling HA services (`light.turn_on`, `number.set_value`, …).

This is the same architectural move as #2 — **get off the HA automation engine** (the measured
bottleneck) — but the logic lives **in HA** instead of in each ESP. Because it operates on **HA
entities**, it is platform-agnostic by default: MIDI numbers, Zigbee, lights, media_players, helpers
are all just entities to it.

### "#1" is a spectrum, not one thing

| Form | Scaffolding | Runs | Maintenance | Good for |
|---|---|---|---|---|
| **pyscript** (HACS) | a `.py` with `@state_trigger` | in-process | **low** | homelab, fast iteration |
| **AppDaemon app** (à la ControllerX) | a small app class | separate process | low-medium | richer apps, isolation |
| **Full custom integration** | manifest + `config_flow` + entity/registry tracking + HACS packaging | in-process | **high** (tracks HA core API churn) | shipping a product, UI config |

All three get the architectural win. **For our use, pyscript (or AppDaemon) is the pragmatic "#1"**
and avoids most of the maintenance burden a full integration carries. A full integration only earns
its scaffolding if you want a polished config-flow UI and to distribute it broadly.

## 3. How it works (data flow)

```mermaid
graph LR
  S[surface entities<br/>MIDI numbers, encoders] -- state_changed --> P[central sync<br/>pyscript / app / integration]
  T[target entities<br/>light / media_player] -- state_changed --> P
  P -- light.turn_on / number.set_value --> T
  P -- number.set_value --> S
```

1. A surface moves → its HA entity changes → the sync code's listener fires → it scales and calls
   `light.turn_on` on the target.
2. The target changes (from *any* source — the surface, Zigbee, the app, an automation) → the
   sync code's listener fires → it writes every *other* surface in that group to match.
3. Convergence stops the loop (see below). Followers track the **entity**, not the source, so the
   whole heterogeneous mesh composes for free.

### Loop avoidance — cleaner than automations
Two robust options, both better than the YAML `parent_id`/global-bool gymnastics:
- **Deadband convergence (simplest):** only write when the value differs by more than a tolerance
  (e.g. ±1 after 0-127 ↔ 0-255 scaling). Once everything agrees, every write is a no-op, so the loop
  self-terminates. No flags, no context needed.
- **Context tagging (exact):** the code *made* the write, so the resulting `state_changed` carries
  its service `Context`; it can recognise and ignore its own echoes precisely. Use when you want
  zero redundant writes rather than relying on a deadband.

### Scaling / grouping / transforms
All in plain Python: per-group ranges, curves, one-control-→-many-lights, min/max, on/off rules.
This is where #1 is genuinely more capable than #2.

### Arbitration ("who's driving") — the honest weak spot
When a user is **physically holding** a motorized fader and the target changes from elsewhere, the
central code would write the fader and **fight the hand**. HA must *infer* "this surface is being
actively moved" — e.g. skip writing a surface that itself changed within the last N ms, or via
`Context`. This is the same inference pain we hit with automations; it's **cleaner in code** than in
YAML, but it's still inference. (For stateless **encoders** this is a non-issue — nothing to fight.)

## 4. Concrete sketch (pyscript) — one bidirectional group

This is the whole logic for a light ↔ its absolute surfaces, both directions, with scaling and the
deadband guard. ~18 lines; handles **N** surfaces in the group; add groups by copying the constants
or looping a table.

```python
# pyscript/office_light_sync.py   (HACS "pyscript")
LIGHT = "light.office_ceiling_2"
SURFACES = ["number.office_midi2_fader_1", "number.office_midi2_knob_g1_1"]
SURF_MAX, BRI_MAX, DEAD = 127, 255, 1

def to_bri(v):  return round(float(v) * BRI_MAX / SURF_MAX)
def to_surf(b): return round(float(b) * SURF_MAX / BRI_MAX)

@state_trigger(*SURFACES)                      # any surface moved (incl. physical MIDI)
def surface_to_light(value=None, **kw):
    if value in (None, "unknown", "unavailable"):
        return
    target = to_bri(value)
    cur = int(state.getattr(LIGHT).get("brightness") or 0)
    if abs(target - cur) > DEAD:               # deadband breaks the loop
        light.turn_on(entity_id=LIGHT, brightness=target, transition=0)

@state_trigger(LIGHT)                          # target changed (surface, Zigbee, app, lamp…)
def light_to_surfaces(**kw):
    bri = int(state.getattr(LIGHT).get("brightness") or 0) if state.get(LIGHT) == "on" else 0
    for s in SURFACES:
        want = to_surf(bri)
        if abs(round(float(state.get(s) or -999)) - want) > DEAD:
            number.set_value(entity_id=s, value=want)   # moves motor / updates surface
```

- **Relative encoders** are even smaller — listen to the encoder entity, compute
  `delta = new - old`, call `light.turn_on(brightness_step_pct=delta*step)`. (Though deltas are
  arguably more natural to emit in firmware — see #2.)
- **Scale-up:** replace the constants with a `GROUPS = [ {...}, ... ]` table and register triggers
  in a loop (pyscript supports trigger factories). Adding a mapping = one table row, **no reflash**.

### Full-integration shape (if you ever go that far)
`custom_components/surface_sync/` with: `manifest.json`, `__init__.py` (set up listeners via
`async_track_state_change_event`), `config_flow.py` (UI to define groups), `const.py`, plus
`async_call_service(...)` for writes and `Context` for echo suppression. Same logic as the pyscript,
wrapped in HA's integration lifecycle + a config UI. Much more boilerplate; only worth it for a
shippable product.

## 5. What #1 does NOT do (→ hybrid)

- **The motorized-fader hard parts stay in firmware.** Light-lag, the ±1 follow round-trip nudge,
  and especially the **snapshot read-before-correct** are device-MIDI concerns; #1 *cannot* do them
  — it just commands the number. (`bcf2000-snapshot-resync.md`.)
- **It loses the ESP's ground truth** about which surface the hand is on (must infer; §3).

So the natural shape is a **hybrid**: **#1 for the general entity sync** (encoders, lights, groups,
Zigbee, the whole mesh) **+ keep the motorized fader's snapshot / ground-truth in firmware.** The
central code commands the fader's number; the firmware owns the motor specifics.

## 6. Throughput (measured live on `midi2`)

| Path | Rate | Drops |
|---|---|---|
| HA automation engine (what #1 replaces) | ~6-12/s | — |
| HA → ESP (`number.set_value`) | ~58/s | 0 |
| ESP → HA service call | ~59/s | 0 |

#1 calls `async_set_value`/services directly (no template/per-run engine overhead), so it clears the
~18-30/s a live surface needs with margin. Throughput is **not** a concern for #1.

## 7. Pros

| Pro | Why it matters |
|---|---|
| Kills the proven bottleneck | direct service calls, no automation-engine overhead |
| Central, single source of logic | all mappings/scaling/arbitration/guards in one reviewed place |
| **No per-device flash** | add/change a mapping = edit config; big for a fleet & iteration |
| Platform-agnostic / whole mesh | operates on HA entities → MIDI, Zigbee, lights, helpers uniformly |
| Does what #2 can't cleanly | **groups**, **transforms/curves**, neither-is-canonical sync, central debounce/arbitration |
| Cleaner loop avoidance | deadband convergence or `Context`, not `parent_id` YAML |
| No per-device security toggle | runs in HA; no `allow_service_calls` on every controller |
| Testable off-hardware | Python unit tests / CI; no device or reflash to validate logic |
| Observability | can expose diagnostics (active driver, lag, drops) centrally |

## 8. Cons

| Con | Severity |
|---|---|
| You build & own software | real even as pyscript; full integration = ongoing HA-API upkeep |
| **Loses the ESP's ground truth** | active-driver must be *inferred* (timing/Context) — fine for encoders, the weak spot for held motorized faders |
| Doesn't touch motor hard parts | snapshot/read-before-correct stay firmware regardless |
| Central blast radius | if it errors/reloads, **all** sync stops fleet-wide (#2 degrades per-device) |
| Config/UX design burden | you design the group/scaling/arbitration schema (+ config flow for a full integration) |
| HA-version fragility | state-tracking/service/config APIs shift across releases; native ESPHome pieces are steadier |
| Reinvention risk | overlaps ControllerX / pyscript patterns / light-groups — survey before building |

## 9. When to pick #1 (vs #2)

- **#1** if mappings are **many / fluid / group-y / transformed**, you value **central no-flash
  management + testability**, and accept owning Python (ideally pyscript-light).
- **#2** if mappings are **few / stable**, you want **native pieces + ground-truth motor handling**,
  and prefer no central process.
- **Our stated reality** (few stable mappings, controllers in different rooms, one motorized device)
  leans **#2 for the fader**, with **#1 attractive once there are many encoders/lights to manage
  centrally** — i.e. grow into the **hybrid**.

## 10. Before building (open items)

- [ ] **Survey existing tools first** — ControllerX (button→light, AppDaemon), pyscript community
      patterns, HA light-groups / `min_max` etc. Don't reinvent a generic mirror if one exists.
- [ ] Choose the form: **pyscript** (recommended start) vs AppDaemon vs full integration.
- [ ] Decide loop-guard style: deadband (simple) vs `Context` (exact).
- [ ] Define the group/scaling/transform schema (table-driven config).
- [ ] Decide arbitration for held motorized faders (recency window / `Context` skip), or accept that
      faders are handled firmware-side (hybrid).
- [ ] Keep motor snapshot/read-before-correct in firmware (`bcf2000-snapshot-resync.md`).

## 11. References

- `sync-approaches-overview.md`, `surface-sync-direct.md`, `bcf2000-snapshot-resync.md`.
- pyscript (`@state_trigger`, `state.get/getattr`, `service.call`), AppDaemon / ControllerX,
  HA `async_track_state_change_event`, service `Context`, `config_flow`.
- Measurements taken live on `midi2` this session (automation engine ~6-12/s vs API ~58-59/s,
  zero drops).
