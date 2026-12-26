# MIDI hardware wiring (XIAO ESP32C6 <-> BCF2000)

Two independent one-way links. Verify them separately — a fault in one does not
affect the other, and the symptom tells you which:

| Link | Direction | ESP pin | Symptom when broken |
|---|---|---|---|
| MIDI IN  | BCF MIDI OUT -> ESP | RX = D7 / GPIO17 | Moving faders/buttons does nothing in HA |
| MIDI OUT | ESP -> BCF MIDI IN  | TX = D6 / GPIO16 | HA changes don't move motors / LEDs (surface never follows) |

## 5-pin DIN pinout (looking at the SOCKET face / solder side of a plug)

```
        2  = GND / shield
   4         5      = the signal pair
 1               3  = unused (NC)

 Physical order, left to right:  1   4   2   5   3
```

Pin 2 is the middle one. Pins 4 and 5 flank it — those two carry the current
loop. Pins 1 and 3 (outermost) are unused. **Swapping 4 and 5 is the classic
breadboard mistake**: the loop then reverse-biases the receiver's opto LED and
nothing decodes (the anti-parallel 1N4148 protects it, but no data flows).

---

## 1. MIDI IN  (BCF MIDI OUT -> ESP RX)  — VERIFIED WORKING

Opto-isolated, as the MIDI spec requires. This is the circuit that has been
running.

```
BCF "MIDI OUT" socket
  DIN 4 ──[220Ω]──► PC900 pin 1 (Anode)
  DIN 5 ───────────► PC900 pin 2 (Cathode)
  Diode anti-parallel across pins 1↔2 (band/cathode → pin 1),
  between the 220Ω and the chip. 1N4001 in use; any 1N400x or 1N4148 works.

PC900 (output side, 3.3 V domain)
  pin 6 = Vcc = 3.3 V   (+ 0.1 µF to pin 5, close to the chip)
  pin 5 = GND
  pin 4 = Vo ──┬──► ESP RX (D7 / GPIO17)
               └──[1 kΩ pull-up]──► 3.3 V
  pin 3 = NC
```

The 1 kΩ goes on the **pin 4 / D7** node. On pin 5 it would only bridge
3.3 V to GND, and the link would then run on the ESP's weak internal pull-up
(enabled on `rx_pin` in the YAML as a backup), which is sensitive to noise.

> **WARNING — these PC900 parts do NOT match the Sharp datasheet pinout.**
> The output-side pins were found empirically with a diode-mode pin map
> (LED = the ~1.2 V pair = anode/cathode; GND = the pin reading ~0.6 V to most
> others). The datasheet (pin4=Vcc, pin5=Vo, pin6=GND) is WRONG for these.
> Confirm any new batch the same way.

### Alternative: 6N138 (documented, not the one in use)

```
DIN 4 ──[220Ω]──► 6N138 pin 2 (anode)
DIN 5 ──[1N4148]──► 6N138 pin 3 (cathode)   (cathode toward pin 3)

6N138 output side (3.3 V):
  pin 5 = GND
  pin 6 = Vo ──┬──► ESP RX (GPIO17)
               └──[1 kΩ pull-up]──► 3.3 V
  pin 7 = Base ──[10 kΩ]──► GND
      (base-discharge resistor; speeds up the slow Darlington.
       NEVER tie pin 7 to Vcc — that jams Vo low and nothing decodes.
       On a 6N138 pin 7 is the output base, NOT an enable like the 6N137.
       May also be left floating / NC.)
  pin 8 = Vcc = 3.3 V   (+ 0.1 µF to GND)
  pins 1, 4 = NC
```

---

## 2. MIDI OUT  (ESP TX -> BCF MIDI IN)  — RECONSTRUCTED, VERIFY ON THE BOARD

> This half was never written down. Values below are the ones on the actual
> breadboard (reported 2026-08-01): **47 Ω on DIN 4 to +3.3 V, 10 Ω on DIN 5 to
> ESP TX** — the MIDI Association's 3.3 V pair (33/10) with 47 Ω substituted.
> Loop current ~7.6 mA.

No optocoupler here: isolation is the *receiver's* job, so a MIDI OUT is just
the ESP's UART TX driving the current loop through two resistors.

```
 3.3 V ──[47 Ω]──► DIN 4  ─┐        (R_a — MUST be the 3.3 V rail, not 5 V:
                           ├─► BCF     a higher rail leaks current at idle and
 ESP TX ──[10 Ω]──► DIN 5  ─┘  "MIDI IN"  the BCF reads a permanent break)

 DIN 2 ──► GND        (shield; optional but recommended)
 DIN 1, 3 = NC
```

Current flows only while TX is LOW (MIDI logical 0 = current ON; idle/mark =
no current). The BCF's own input opto + its internal 220 Ω are the rest of the
loop:

```
I = (3.3 V − Vf_opto) / (R_a + R_b + 220 Ω)      Vf_opto ≈ 1.2 V
```

| R_a / R_b | Loop current | Note |
|---|---|---|
| 220 Ω / 220 Ω | ~3.2 mA | classic 5 V values reused at 3.3 V — usually works, marginal |
| 100 Ω / 100 Ω | ~5 mA | on-spec at 3.3 V |
| 33 Ω / 10 Ω | ~8 mA | MIDI Association's 3.3 V recommendation; robust |

Any of these will drive a BCF. If the link was working before, restore whatever
values are already on the board.

---

## Fault-finding checklist (breadboard)

1. **Ground.** ESP GND, opto GND, and DIN 2 must all be the same rail. A lifted
   ground rail breaks both directions.
2. **DIN 4/5 not swapped** on either socket (see pinout above).
3. **MIDI IN test** (BCF -> ESP): move a fader; with the ESP log attached
   (`uv run esphome logs midi/midi2.yaml --device midi2.local`) you should see
   `MIDI msg: type=0xB0 ...` lines at VERBOSE. Also the matching HA number
   entity updates.
4. **MIDI OUT test** (ESP -> BCF): press the **Resync Surface** button in HA.
   Every motor fader and LED should snap to the HA state at once. Nothing
   moving = TX path dead.
5. **Scope/meter on TX:** idle TX sits at 3.3 V (no loop current). During
   traffic it pulses low. If TX is stuck low, the loop draws current
   continuously and the BCF sees a permanent break/garbage.
6. **3.3 V rail** present at the opto Vcc pin and at R_a.
