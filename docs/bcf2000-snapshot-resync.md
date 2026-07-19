# Motorized fader firmware module — local authority + reconcile

(Filename kept for back-links; scope is now the whole motorized-fader firmware module, of which the
BCF2000 snapshot read-back is the *reconcile* mechanism.)

Status: **DEFERRED (Phase D) — still designed, not implemented.** The surrounding sync layer
(Phases A/B/C/E) shipped 2026-06-30 in the `midi` component; this motorized-fader snapshot
read-before-correct was intentionally NOT built because the SysEx Data-Request command byte is
unconfirmed (§3/§6) and shipping it blind would fire an unverified SysEx at the hardware. The
Phase-C reconcile (silent re-write) already covers encoders fully and faders with a ±1 nudge;
add this only if drift proves real. Current live fallback: connect-time re-sync + the manual
"Resync Surface" button. Companion docs: `sync-approaches-overview.md`, `surface-sync-direct.md`
(#2), `sync-approach-1-custom-integration.md` (#1).

---

## 0. Why this lives in firmware in EVERY approach

Only the device can know **"is a hand on this fader right now."** A central HA service (#1) only
sees the resulting state stream and can at best *infer* it from timing; the ESP either has true
touch detection or the best possible proxy (it's the one receiving the movement stream). So the
**"don't fight the hand / reconcile when idle" logic is firmware regardless of #1 vs #2.**

Consequence — a clean boundary that *decouples* the architecture decision:

- **Firmware (this module):** local authority while touched/moving + reconcile when idle.
- **Sync layer (#1 or #2):** value propagation between entities.

To the sync layer the fader is just **"a surface that sometimes leads and otherwise follows"** — it
needs zero touch/active awareness. This is the standard DAW control-surface pattern (touch ⇒ local
authority; release ⇒ re-sync to the host).

## 1. The state machine

```mermaid
stateDiagram-v2
  [*] --> IDLE
  IDLE --> ACTIVE: touch OR incoming fader CC
  ACTIVE --> ACTIVE: further movement (reset quiet timer)
  ACTIVE --> IDLE: quiet ~Nms OR touch release
```

- **IDLE — follower.** The fader mirrors the source of truth: incoming follow-writes move the motor
  to match the entity. Normal sync behavior.
- **ACTIVE — local authority.** The user is moving it. The fader:
  1. **drives the source of truth live** (its position streams out → light/other surfaces follow it), and
  2. **suppresses incoming HA→motor writes** so the motor never fights the hand (**suppression job #1**).
- **ACTIVE → IDLE** after a quiet window (~few hundred ms with no movement) or touch release →
  **reconcile**: compare the actual physical position to the source of truth and correct **only if
  it diverged** (**suppression job #2** — don't blindly re-drive; see §3).

### The two suppression jobs (don't conflate them)
1. **Gate incoming during ACTIVE** — drop/defer `control()` motor writes while the hand is on it.
2. **Read-before-correct on reconcile** — never blind-write on idle; only move if actually off
   (avoids audible motor hunting when already aligned).

## 2. The "is being moved" signal

- **Touch-sensitive hardware (e.g. Mackie-style):** ground truth — touch/release drives the state
  machine directly. Cleanest; skip the timing heuristic.
- **BCF2000 (NOT touch-sensitive):** we **measured** that the BCF *transmits physical moves and
  suppresses motor-driven ones* (the "no motor echo" result). Therefore **incoming fader CC ⇒ a
  human is moving it.** The BCF's own firmware gives us the physical-vs-motor discrimination that
  touch sensors would. So: `ACTIVE = received a fader CC within the last ~Nms`.
  - **Caveat — hardware-dependent:** this trick relies on the no-echo behavior. A different
    motorized fader that *echoes* its motor moves would blur the signal; there you'd need real touch
    detection or fall back to the feedback-suppression window we prototyped earlier.
  - On raw hardware (no touch, possible echo) you'd also have to distinguish the ESP's *own commanded
    motor travel* from physical input (track "command outstanding" vs unexpected movement).

## 3. Reconcile mechanism — BCF2000 snapshot read-back (read-before-correct)

The reconcile in §1 must read the fader's *actual* pot position **without moving it**, so it can
correct only when needed. The BCF2000 supports exactly this.

### The primitive: SysEx "Data Request → Snapshot"
B-Control MIDI Implementation v1.2.9 §23.4 defines a SysEx **Data Request** whose reply is a
**Snapshot**: *"Requests current element values. Reply: snapshot."* A snapshot transmits the present
value of every control as ordinary MIDI (CCs, per the preset's output defs) and **does not move any
motor** — reading is silent. (Manual equivalent for testing: hold **Edit + preset-right** on the
unit.)

### SysEx framing (from `midi/tools/bcl_upload.py`)
```
F0 00 20 32 <devid> <model> <cmd> <payload...> F7
   00 20 32 = Behringer manufacturer id
   devid    = 0x7F wildcard
   model    = 0x14 (BCF2000)
   cmd      = 0x20 BCL line | 0x21 BCL reply (known, used by bcl_upload.py)
            = <DATA REQUEST>  <-- TODO: confirm exact command byte from §23.4 of the 1.2.9 doc.
                                  `midi/tools/probe.syx` may already exercise it.
```

### Algorithm (one request reconciles ALL faders)
1. Firmware sends the Data-Request SysEx.
2. BCF streams back current values as CCs (silent — no motor motion).
3. For each motorized fader: drive the motor **only if** `abs(actual - target) > THRESHOLD` (~1-2 of
   0-127). Aligned faders get nothing → no hunting.

### Firmware nuance — "expecting snapshot" window
The snapshot reply arrives as CCs *identical in shape* to a hand move. Right after sending the
request, open a short window and treat the incoming burst as **reconcile-reads** (update known
position + diff) — **not** as user moves (must not enter ACTIVE / drive the truth from them). The ESP
knows it asked, so the flag is clean.

### When to reconcile
- On API (re)connect / boot (catch changes that happened while offline).
- Optional low-rate periodic (catches motor undershoot drift) — only worth it if drift proves real.
- The existing **manual "Resync Surface" button** is the zero-effort fallback.

> **To confirm on the unit** (~2 min, reuse the ESP-log capture): send the Data-Request (or press
> Edit+preset-right); verify a CC burst arrives; verify **no fader physically moves**; confirm the
> request does **not** recall/alter the active preset.

## 4. Contention (two motorized faders, two people, simultaneously)

You **cannot** reconcile two absolute physical positions while both hands are on them — physics. The
behavior is acceptable and self-healing:
- Both are ACTIVE → both drive the source of truth → the truth (and idle followers/light) **jitter**
  between the two values (chaotic but bounded).
- Neither fader fights the other (each suppresses incoming while ACTIVE).
- On release, each goes IDLE and **reconciles to the truth** → they converge; **last-writer-wins**.

No central arbiter can do better without overriding someone's hand, so don't build one.

## 5. Per-indicator relevance (why this is motor-specific)
- **Motorized faders:** the whole point — they can physically drift and a blind correction is
  audible. Read-before-correct + the ACTIVE gate are essential.
- **LED rings / displays:** can't drift on their own (show whatever was last written) — covered by
  the connect-time follow; no snapshot needed.
- **Physical bumps:** transmitted live as normal CC moves (they put the fader into ACTIVE), so the
  truth stays in sync without polling.

## 6. Open items / pickup checklist
- [ ] Confirm exact Data-Request command byte/payload from B-Control MIDI Implementation v1.2.9 §23.4
      (and whether `midi/tools/probe.syx` already contains it).
- [ ] Verify on the unit: snapshot transmits current values, **no motor motion**, **no preset
      recall**.
- [ ] Implement the `IDLE↔ACTIVE` state machine in the `midi` component (ACTIVE = recent fader CC;
      gate incoming motor writes during ACTIVE; reconcile on quiet/`Resync`).
- [ ] Implement the "expecting snapshot" reconcile-read window + the `abs>THRESHOLD` correction.
- [ ] Pick `THRESHOLD` (~1-2/127) and the quiet window (~200-400 ms) and the reconcile triggers.
- [ ] (If touch hardware is ever used) wire touch/release directly into the state machine.

## 7. References
- B-Control MIDI Implementation v1.2.9 (§23.4 snapshot / data request):
  https://mountainutilities.eu/system/files/download/BC-MIDI-Implementation-1.2.9.pdf
- Snapshot Send vs Single Preset Dump:
  https://manualsdump.com/en/manuals/behringer-bcr2000/142314/18
- BCF2000 SysEx / key-combo commands: https://www.lassi.be/manual/ui/sysexCommands.html
- Repo: `midi/tools/bcl_upload.py` (SysEx framing), `midi/tools/probe.syx` (existing probe).
- Measured this session: BCF transmits physical moves, suppresses motor-driven ones (basis for the
  "incoming CC ⇒ physical" signal); API ~58-59/s both directions.
