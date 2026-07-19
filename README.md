Project to integrate midi control surfaces to home-assistant to control stuff.

The plan is to use a midi device (Behringer BFC2000) with a esphome microcontroller (Seeed Studio esp32c6) with https://github.com/muxa/esphome-midi/ for the integration.

to compile:
```
uv run esphome compile midi2.yaml
```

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
      # reconcile_threshold: 1     # min source-units divergence to re-drive
```

Behaviour: physical move / UI drag → `light.turn_on brightness=…`
(value 0 → `light.turn_off`); external light change → the motor/LED ring is
re-asserted, but **gated while you are moving the surface** and reconciled when
it goes quiet. Two surfaces mapped to the same light stay mirrored through the
light (the entity is the single source of truth). Multiple surfaces / lights:
repeat the block per number.

**Per-device prerequisite (one-time, manual):** Settings → Devices & Services →
ESPHome → the device → Configure → **"Allow the device to perform Home
Assistant actions"** (`allow_service_calls`). Without it HA silently rejects the
light commands. The `sync:` block requires the `api:` component (validated at
compile time).

Scope: light entities only for now (on/off + brightness). The pure sync logic
(`SyncEngine`) is host-unit-tested in `tests/test_sync_engine.cpp`. See
`plan.md` ("Part 2") and `docs/` for the full design and the deferred
motorized-fader snapshot reconcile (Phase D).
