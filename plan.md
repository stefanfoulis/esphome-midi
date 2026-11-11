# Plan: Custom ESPHome MIDI Component (esp-idf, Bidirectional)

## Goal

Build a custom ESPHome external component that:
- Works on ESP32C6 with the **esp-idf** framework (no Arduino dependency)
- Communicates with a **Behringer BFC2000** (and other standard MIDI devices) over traditional UART (5-pin DIN, 31250 baud)
- Is **bidirectional**: reads fader/knob/button values from the BFC2000 AND sends values back (to move motorized faders when HA state changes)
- Exposes controls to Home Assistant as appropriate entity types

## Development Environment

- **Python tooling**: `uv` (run commands with `uv run`)
- **Compile command**: `uv run esphome compile examples/midi2.yaml`
- **Layout note**: this plan predates the repository layout; paths below written as
  `midi/...` now live at the repository root (`components/`, `tests/`, `test_compile/`,
  `docs/`), and `midi/midi2.yaml` is `examples/midi2.yaml`.
- **C++ test tooling**: cmake + GoogleTest (fetched via FetchContent)
- **OS**: Linux

### Current Workspace State

Files that **already exist**:
- `midi/midi2.yaml` — Device config (uart/midi sections currently commented out, ready to be re-enabled once component exists)
- `midi/secrets.yaml` — WiFi credentials, API keys
- `midi/plan.md` — This plan

Files/directories that **need to be created**:
- `midi/components/midi/` — The custom component (all `.py`, `.h`, `.cpp` files)
- `midi/tests/` — GoogleTest unit tests + CMakeLists.txt
- `midi/test_compile/` — ESPHome compile test YAML

### ESPHome Component Conventions

Key patterns the implementation MUST follow:
- Python codegen uses `async def to_code(config)` (async, not sync)
- Use `cg.new_Pvariable(config[CONF_ID])` to instantiate C++ objects
- Platform registration: parent component exposes `register_midi_sensor(sensor)` etc.
- C++ classes inherit from `Component` and override `setup()`, `loop()`, `dump_config()`
- UART access: inherit `uart::UARTDevice`, use `available()`, `read_byte()`, `write_byte()`
- Namespace: `esphome::midi`
- No `CODEOWNERS` needed for local external components
- All config keys use snake_case, matching ESPHome `CONF_*` constants where possible

## Background & Research

### Existing Components (why none work)

| Component | Problem |
|-----------|---------|
| [muxa/esphome-midi](https://github.com/muxa/esphome-midi) | Arduino-only (ESP32C6 requires esp-idf), receive-only (no midi_out), unmaintained |
| [bogdanr/esphome-ble-midi](https://github.com/bogdanr/esphome-ble-midi) | BLE transport only (BFC2000 uses 5-pin DIN MIDI), no UART support |
| [bernikr/esphome-midi](https://github.com/bernikr/esphome-midi) | Fork of muxa, vendors MIDI lib, still Arduino-only and receive-only |

### Useful References

- **[bogdanr/esphome-ble-midi](https://github.com/bogdanr/esphome-ble-midi)** — Best architectural reference. Modern esp-idf component with bidirectional send actions, automation triggers, Home Assistant service calls, profiles, and entity exposure. Our component should follow a similar pattern.
- **[mprosk/midi-c](https://github.com/mprosk/midi-c)** — Pure C byte-wise MIDI parser for embedded platforms. MIT licensed. No dependencies. Handles running status, channel messages, system messages. Could be vendored directly.
- **MIDI 1.0 Specification** — The protocol is trivially simple: 31250 baud UART, no flow control. Messages are 1-3 bytes (status + data).

### MIDI Protocol Quick Reference

```
Baud rate: 31250
Byte format: 8-N-1

Status bytes (high bit set, 0x80-0xFF):
  0x8n = Note Off          (+ 2 data bytes: note, velocity)
  0x9n = Note On           (+ 2 data bytes: note, velocity)
  0xAn = Poly Aftertouch   (+ 2 data bytes: note, pressure)
  0xBn = Control Change    (+ 2 data bytes: controller#, value)
  0xCn = Program Change    (+ 1 data byte: program#)
  0xDn = Channel Pressure  (+ 1 data byte: pressure)
  0xEn = Pitch Bend        (+ 2 data bytes: LSB, MSB)

  n = channel (0-15)
  Data bytes: 0x00-0x7F (high bit clear)
  Running status: status byte can be omitted if same as previous
```

### Behringer BFC2000 Specifics

- 8 motorized faders (100mm) — send/receive CC messages (configurable CC numbers)
- 8 rotary encoders — send CC or relative CC
- 32 buttons — send Note On/Off or CC
- Standard MIDI DIN connectors (In + Out)
- Faders respond to incoming CC messages by moving to the received position
- Default: faders are CC 1-8 on channel 1 (configurable via the device's setup menu)

## Architecture

### Component Name: `midi`

```
components/
└── midi/
    ├── __init__.py          # Component registration, config schema, code generation
    ├── midi_component.h     # Main component class (MidiComponent)
    ├── midi_component.cpp   # Loop: read UART, parse, dispatch; send queue
    ├── midi_parser.h        # Stateful byte-wise MIDI parser (pure C++, no deps)
    ├── midi_parser.cpp      # Parser implementation
    ├── midi_output.h        # MIDI message encoding/sending
    ├── midi_output.cpp      # Encode and write to UART
    ├── send_actions.h       # ESPHome automation actions (send_control_change, etc.)
    ├── number/
    │   ├── __init__.py      # Number platform (for CC faders/knobs)
    │   └── midi_number.h    # MidiNumber class
    ├── sensor/
    │   ├── __init__.py      # Sensor platform (read-only CC values if needed)
    │   └── midi_sensor.h    # MidiSensor class
    └── binary_sensor/
        ├── __init__.py      # Binary sensor platform (buttons, connection status)
        └── midi_binary_sensor.h
```

### Key Design Decisions

1. **No external MIDI library** — The protocol is simple enough (< 200 lines of parser code) that vendoring a library adds complexity without benefit. We write a clean, minimal parser inspired by `mprosk/midi-c` but in C++ style matching ESPHome conventions.

2. **ESPHome `number` platform for faders** — The `number` entity in HA is bidirectional: HA can set a value (which sends CC to the BFC2000), and incoming CC updates the entity state. This is exactly the motorized fader use case.

3. **UART component as transport** — Use ESPHome's built-in `uart` component for the serial transport. It already supports esp-idf and handles the low-level UART driver.

4. **Single component instance per UART** — One `midi:` block per UART bus. Multiple entities (numbers, sensors, binary_sensors) reference the parent midi component.

5. **Automation triggers** — Expose `on_control_change`, `on_note_on`, `on_note_off`, `on_message` triggers for advanced use cases.

6. **Send actions** — Expose `midi.send_control_change`, `midi.send_note_on`, `midi.send_note_off`, `midi.send_program_change` actions for automations.

### Data Flow

```
┌─────────────┐     MIDI DIN      ┌─────────────┐      HA API       ┌──────────────┐
│  BFC2000    │ ───── OUT ──────► │   ESP32C6   │ ─────────────────► │Home Assistant│
│             │ ◄──── IN  ─────── │   (midi)    │ ◄───────────────── │              │
└─────────────┘                   └─────────────┘                    └──────────────┘

Receive path:
  UART RX → MidiParser → dispatch by type → update Number/Sensor/BinarySensor entity → HA state update

Send path:
  HA sets Number entity → MidiNumber::control() → MidiComponent::send_control_change() → encode → UART TX
  OR
  ESPHome automation action → MidiComponent::send_*() → encode → UART TX
```

## Implementation Steps

### Phase 0: Skeleton & Test Infrastructure

0. **Create directory structure**
   - `midi/components/midi/` — component source
   - `midi/tests/` — GoogleTest unit tests
   - `midi/test_compile/` — ESPHome compile test YAML

1. **Minimal component skeleton that compiles**
   - `__init__.py` with bare config schema (just `uart_id`)
   - `midi_component.h/.cpp` — empty class extending `Component` + `uart::UARTDevice`, with `setup()` and `loop()` stubs
   - Verify: `uv run esphome compile midi/midi2.yaml` succeeds (uncomment uart + midi sections in midi2.yaml)

2. **Stub `midi_parser.h/.cpp`**
   - Declare `MidiParser` class and `MidiMessage` struct (header only, empty implementation)
   - `parse_byte()` method exists but does nothing yet

3. **Stub `midi_output.h/.cpp`**
   - Declare `encode_control_change()`, `encode_note_on()`, `encode_note_off()` (return empty vectors)

4. **Set up GoogleTest**
   - `tests/CMakeLists.txt` with FetchContent for GoogleTest
   - `tests/test_midi_parser.cpp` — one trivial passing test (e.g. `MidiParser` can be instantiated)
   - `tests/test_midi_output.cpp` — one trivial passing test
   - Verify: `cd midi/tests && cmake -B build && cmake --build build && cd build && ctest` passes

5. **Set up compile test**
   - `test_compile/test.esp32-c6-idf.yaml` — minimal config referencing the local component
   - Verify it compiles

**Exit criteria**: Tests run green (trivial), component compiles on ESP32C6, TDD loop is ready.

### Phase 1: Minimal Receive-Only (get it compiling and working)

## Hardware schema

```
DIN Pin 4 ──[220Ω]──► 6N138 pin 2 (anode)
DIN Pin 5 ──[1N4148]──► 6N138 pin 3 (cathode)
                (diode cathode toward pin 3,
                 i.e. across the LED, reverse-protect)

6N138 (output side, 3.3V domain):
  pin 5 = GND
  pin 6 = VO  ──┬──► ESP32 UART RX (D7 / GPIO17)
                └──[1kΩ pull-up]──► 3.3V
  pin 7 = Base ──[10kΩ]──► GND
                (base-discharge resistor; speeds the slow Darlington.
                 NEVER tie pin 7 to Vcc — that holds the output
                 transistor permanently ON, jamming VO low, so no
                 bytes ever decode. On a 6N138 pin 7 is the output
                 base, NOT an enable like the 6N137. May also be
                 left floating / NC.)
  pin 8 = Vcc = 3.3V
  pins 1, 4 = NC
  Add 0.1µF decoupling cap between pin 8 and GND
```

```
PC900 — VERIFIED WORKING circuit.

WARNING: these PC900 parts do NOT match the Sharp datasheet pinout.
The output-side pins were found empirically with a diode-mode pin map
(LED = ~1.2V pair = anode/cathode; GND = the pin reading ~0.6V to the
most other pins). Confirm any new batch the same way — the datasheet
(pin4=Vcc, pin5=Vo, pin6=GND) is WRONG for these.

Empirical pinout (notch up), confirmed by diode test:
  pin 1 = Anode      (input LED +)
  pin 2 = Cathode    (input LED -)
  pin 3 = NC
  pin 4 = Vo         (open-collector output)
  pin 5 = GND
  pin 6 = Vcc = 3.3V

 DIN 4 ──[220Ω]──► PC900 pin 1 (anode)
 DIN 5 ──────────► PC900 pin 2 (cathode)
 1N4148 anti-parallel across pins 1↔2 (band/cathode → pin 1)

 PC900 pin 6 = Vcc = 3.3V   (+ 0.1µF to pin 5, close to chip)
 PC900 pin 5 = GND
 PC900 pin 4 = Vo ──┬──► ESP32 RX (D7 / GPIO17)
                    └──[1kΩ pull-up]──► 3.3V
```



## Steps

1. **Create component skeleton**
   - `__init__.py` with config schema (uart_id, channel)
   - `midi_component.h/.cpp` extending `Component` + `uart::UARTDevice`
   - Register as `DEPENDENCIES = ["uart"]`

2. **Implement MIDI parser**
   - Byte-wise state machine in `midi_parser.h/.cpp`
   - Handle: running status, channel voice messages (Note On/Off, CC, Program Change, Pitch Bend), system real-time (clock, active sensing)
   - No SysEx needed initially

3. **Implement `sensor` platform for CC values**
   - Configure: CC number, MIDI channel
   - Updates when matching CC received
   - Exposes raw 0-127 value to HA

4. **Implement `binary_sensor` platform**
   - Connection status (based on active sensing timeout)
   - Note on/off as binary sensors (optional)

5. **Test with BFC2000** — move a fader, see the value in HA

### Phase 2: Bidirectional (send MIDI back)

6. **Implement MIDI output**
   - `midi_output.h/.cpp`: encode status + data bytes, write to UART TX
   - Methods: `send_control_change(channel, cc, value)`, `send_note_on(...)`, etc.

7. **Implement `number` platform for faders**
   - ESPHome Number entity (0-127 range, or scaled)
   - `control()` method sends CC to BFC2000 (moves the motorized fader)
   - Incoming CC updates the number state (without re-sending — avoid feedback loops)
   - Key: distinguish between "user moved fader" vs "HA set value" to prevent echo

8. **Implement send actions for automations**
   - `midi.send_control_change` action
   - `midi.send_note_on` / `midi.send_note_off` actions
   - Templatable parameters (channel, cc, value can be lambdas)

9. **Test bidirectional** — change a light brightness in HA → fader moves; move fader → light changes

### Phase 3: Polish & Advanced Features

10. **Automation triggers**
    - `on_control_change` (with channel/cc filtering)
    - `on_note_on`, `on_note_off`
    - `on_message` (raw, for anything not covered)

11. **Value scaling** — option to map 0-127 to 0-100% or custom range

12. **Anti-feedback loop logic** — when HA sets a value, suppress the CC echo that comes back from the BFC2000 for a short window (the BFC2000 echoes back received values)

13. **Multiple channel support** — listen on specific channel or OMNI mode

14. **Documentation & example YAML**

## Example Target YAML

```yaml
esphome:
  name: midi2
  friendly_name: Midi2

esp32:
  variant: esp32c6
  flash_size: 4MB
  framework:
    type: esp-idf

logger:
api:
ota:
  - platform: esphome

wifi:
  ssid: !secret wifi_ssid
  password: !secret wifi_password

external_components:
  - source:
      type: local
      path: components

uart:
  id: midi_uart
  baud_rate: 31250
  rx_pin: 17  # D7 on XIAO ESP32C6 (GPIO17 = UART0 RX)
  tx_pin: 16  # D6 on XIAO ESP32C6 (GPIO16 = UART0 TX)

midi:
  id: midi_bus
  uart_id: midi_uart
  channel: 1  # or 'all' for OMNI

# Faders as bidirectional number entities
number:
  - platform: midi
    midi_id: midi_bus
    name: "Fader 1"
    control_change: 1
    min_value: 0
    max_value: 127

  - platform: midi
    midi_id: midi_bus
    name: "Fader 2"
    control_change: 2
    min_value: 0
    max_value: 127

# Buttons as binary sensors
binary_sensor:
  - platform: midi
    midi_id: midi_bus
    name: "Button 1"
    note: 36  # or control_change: 65

  - platform: midi
    midi_id: midi_bus
    name: "MIDI Connected"
    type: connection

# Read-only CC values as sensors (e.g. for encoders)
sensor:
  - platform: midi
    midi_id: midi_bus
    name: "Encoder 1"
    control_change: 16
```

## File-Level Detail

### `__init__.py` (main component)
```python
import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import uart
from esphome.const import CONF_ID, CONF_CHANNEL

DEPENDENCIES = ["uart"]
AUTO_LOAD = ["sensor", "binary_sensor", "number"]
MULTI_CONF = True

midi_ns = cg.esphome_ns.namespace("midi")
MidiComponent = midi_ns.class_("MidiComponent", cg.Component, uart.UARTDevice)

CONFIG_SCHEMA = cv.Schema({
    cv.GenerateID(): cv.declare_id(MidiComponent),
    cv.Optional(CONF_CHANNEL, default=0): cv.int_range(min=0, max=16),
    # channel 0 = OMNI (listen to all)
}).extend(uart.UART_DEVICE_SCHEMA)
```

### `midi_parser.h` (state machine)
```cpp
#pragma once
#include <cstdint>
#include <functional>

namespace esphome {
namespace midi {

enum class MessageType : uint8_t {
  NOTE_OFF = 0x80,
  NOTE_ON = 0x90,
  POLY_AFTERTOUCH = 0xA0,
  CONTROL_CHANGE = 0xB0,
  PROGRAM_CHANGE = 0xC0,
  CHANNEL_PRESSURE = 0xD0,
  PITCH_BEND = 0xE0,
  SYSTEM = 0xF0,
};

struct MidiMessage {
  MessageType type;
  uint8_t channel;  // 0-15
  uint8_t data1;    // note/cc number
  uint8_t data2;    // velocity/value
};

class MidiParser {
 public:
  using Callback = std::function<void(const MidiMessage &)>;
  void parse_byte(uint8_t byte, const Callback &cb);
  void reset();
 private:
  uint8_t running_status_{0};
  uint8_t data_[2]{};
  uint8_t data_index_{0};
  uint8_t expected_length_{0};
};

}  // namespace midi
}  // namespace esphome
```

## Testing Strategy (TDD)

We'll use Test-Driven Development: write tests first, then implement until they pass.

### Test Infrastructure

```
midi/
├── components/midi/         # The ESPHome component (production code)
│   ├── __init__.py
│   ├── midi_parser.h/cpp
│   ├── midi_output.h/cpp
│   └── ...
├── tests/
│   ├── CMakeLists.txt       # GoogleTest build (host-native)
│   ├── test_midi_parser.cpp # Parser unit tests
│   ├── test_midi_output.cpp # Output encoding unit tests
│   └── README.md            # How to run tests
├── test_compile/
│   └── test.esp32-c3-idf.yaml  # ESPHome compile test
└── midi2.yaml               # Real device config
```

### Layer 1: C++ Unit Tests (GoogleTest, host-native)

The parser and output encoder are **pure logic** with no platform dependencies.
They compile and run on the development machine (x86/ARM Linux/Mac).

```cpp
// tests/test_midi_parser.cpp
#include "midi_parser.h"
#include <gtest/gtest.h>

namespace esphome::midi::testing {

TEST(MidiParser, ParsesControlChange) {
  MidiParser parser;
  MidiMessage received{};
  auto cb = [&](const MidiMessage &msg) { received = msg; };

  parser.parse_byte(0xB0, cb);  // CC status, channel 0
  parser.parse_byte(0x07, cb);  // CC# 7 (volume)
  parser.parse_byte(0x64, cb);  // value 100

  EXPECT_EQ(received.type, MessageType::CONTROL_CHANGE);
  EXPECT_EQ(received.channel, 0);
  EXPECT_EQ(received.data1, 7);
  EXPECT_EQ(received.data2, 100);
}

TEST(MidiParser, RunningStatus) {
  MidiParser parser;
  std::vector<MidiMessage> messages;
  auto cb = [&](const MidiMessage &msg) { messages.push_back(msg); };

  parser.parse_byte(0xB0, cb);  // CC status, channel 0
  parser.parse_byte(0x01, cb);  // CC# 1
  parser.parse_byte(0x40, cb);  // value 64 → message 1
  parser.parse_byte(0x02, cb);  // CC# 2 (running status, no new 0xB0)
  parser.parse_byte(0x7F, cb);  // value 127 → message 2

  ASSERT_EQ(messages.size(), 2);
  EXPECT_EQ(messages[0].data1, 1);
  EXPECT_EQ(messages[1].data1, 2);
  EXPECT_EQ(messages[1].data2, 127);
}

TEST(MidiParser, NoteOnVelocityZeroIsNoteOff) {
  MidiParser parser;
  MidiMessage received{};
  auto cb = [&](const MidiMessage &msg) { received = msg; };

  parser.parse_byte(0x90, cb);  // Note On, channel 0
  parser.parse_byte(60, cb);    // note 60 (middle C)
  parser.parse_byte(0, cb);     // velocity 0 → treat as Note Off

  EXPECT_EQ(received.type, MessageType::NOTE_OFF);
}

TEST(MidiParser, SystemRealtimeDoesNotResetRunningStatus) {
  MidiParser parser;
  std::vector<MidiMessage> messages;
  auto cb = [&](const MidiMessage &msg) { messages.push_back(msg); };

  parser.parse_byte(0xB0, cb);  // CC status
  parser.parse_byte(0x01, cb);  // CC# 1
  parser.parse_byte(0xFE, cb);  // Active Sensing (system realtime, interleaved)
  parser.parse_byte(0x40, cb);  // value 64 → should still complete the CC

  // Active sensing may or may not emit a message depending on design
  // But the CC message must complete correctly
  bool found_cc = false;
  for (auto &m : messages) {
    if (m.type == MessageType::CONTROL_CHANGE && m.data1 == 1 && m.data2 == 64) {
      found_cc = true;
    }
  }
  EXPECT_TRUE(found_cc);
}

}  // namespace esphome::midi::testing
```

```cpp
// tests/test_midi_output.cpp
#include "midi_output.h"
#include <gtest/gtest.h>

namespace esphome::midi::testing {

TEST(MidiOutput, EncodesControlChange) {
  auto bytes = encode_control_change(0, 7, 100);
  ASSERT_EQ(bytes.size(), 3);
  EXPECT_EQ(bytes[0], 0xB0);  // CC + channel 0
  EXPECT_EQ(bytes[1], 7);     // controller number
  EXPECT_EQ(bytes[2], 100);   // value
}

TEST(MidiOutput, EncodesNoteOn) {
  auto bytes = encode_note_on(9, 36, 127);
  ASSERT_EQ(bytes.size(), 3);
  EXPECT_EQ(bytes[0], 0x99);  // Note On + channel 9
  EXPECT_EQ(bytes[1], 36);
  EXPECT_EQ(bytes[2], 127);
}

TEST(MidiOutput, ChannelClampedTo15) {
  auto bytes = encode_control_change(16, 1, 64);  // channel 16 → invalid
  EXPECT_EQ(bytes[0] & 0x0F, 15);  // clamped to 15
}

TEST(MidiOutput, ValueClampedTo127) {
  auto bytes = encode_control_change(0, 1, 200);  // value > 127
  EXPECT_EQ(bytes[2], 127);  // clamped
}

}  // namespace esphome::midi::testing
```

### Layer 2: ESPHome Compile Test

Validates the full component (Python codegen + C++ integration) compiles for the target:

```yaml
# test_compile/test.esp32-c3-idf.yaml
esphome:
  name: test-midi
  friendly_name: Test MIDI

esp32:
  variant: esp32c6
  flash_size: 4MB
  framework:
    type: esp-idf

logger:
api:
wifi:
  ssid: "test"
  password: "testtest"

external_components:
  - source:
      type: local
      path: ../components

uart:
  id: midi_uart
  baud_rate: 31250
  rx_pin: 7
  tx_pin: 6

midi:
  id: midi_bus
  uart_id: midi_uart

sensor:
  - platform: midi
    midi_id: midi_bus
    name: "Test CC"
    control_change: 1

number:
  - platform: midi
    midi_id: midi_bus
    name: "Test Fader"
    control_change: 1
```

Run with: `uv run esphome compile test_compile/test.esp32-c3-idf.yaml`

### Layer 3: Integration Tests (manual, later)

Using Python `mido` library + USB-MIDI adapter to send/receive known MIDI bytes and verify the ESP32 responds correctly. Deferred until hardware is wired up.

### CMakeLists.txt

```cmake
cmake_minimum_required(VERSION 3.14)
project(midi_tests)

set(CMAKE_CXX_STANDARD 17)

# GoogleTest via FetchContent
include(FetchContent)
FetchContent_Declare(
  googletest
  GIT_REPOSITORY https://github.com/google/googletest.git
  GIT_TAG v1.14.0
)
FetchContent_MakeAvailable(googletest)

enable_testing()

# Component sources (parser + output only — no ESPHome deps)
add_library(midi_lib
  ../components/midi/midi_parser.cpp
  ../components/midi/midi_output.cpp
)
target_include_directories(midi_lib PUBLIC ../components/midi)

# Test executable
add_executable(midi_tests
  test_midi_parser.cpp
  test_midi_output.cpp
)
target_link_libraries(midi_tests midi_lib GTest::gtest_main)

include(GoogleTest)
gtest_discover_tests(midi_tests)
```

### Running Tests

```bash
cd midi/tests
cmake -B build
cmake --build build
cd build && ctest --output-on-failure
```

### TDD Workflow

For each piece of functionality:

1. **Write a failing test** that describes the expected behavior
2. **Run the test** — confirm it fails (red)
3. **Write minimal code** to make the test pass (green)
4. **Refactor** if needed, keeping tests green
5. **Commit** — small, focused commits

### Test Coverage Goals

| Component | Test Type | Coverage Target |
|-----------|-----------|-----------------|
| `midi_parser` | Unit (GoogleTest) | All message types, running status, edge cases, malformed input |
| `midi_output` | Unit (GoogleTest) | All encode functions, value clamping, channel handling |
| `MidiComponent` | Compile test | Config validates and compiles |
| `MidiNumber` | Compile test + manual | Bidirectional state, feedback suppression |
| Full system | Manual integration | End-to-end with BFC2000 |

## Risks & Mitigations

| Risk | Mitigation |
|------|-----------|
| Feedback loops (CC echo from BFC2000) | Implement a short suppression window (50-100ms) after sending a value; ignore incoming CC that matches what we just sent |
| UART buffer overflow at high message rates | ESPHome's loop() runs frequently; process all available bytes each cycle |
| Running status edge cases | Well-tested parser with unit tests; follow MIDI 1.0 spec strictly |
| BFC2000 configuration mismatch | Document expected CC assignments; make all CC numbers configurable in YAML |

## Timeline Estimate

- Phase 1 (receive, sensor, compile): First working prototype
- Phase 2 (bidirectional numbers): Full BFC2000 integration
- Phase 3 (polish): Production-ready

## Repository Structure

The component will live locally at `midi/components/midi/` and be referenced with:
```yaml
external_components:
  - source:
      type: local
      path: components
```

This allows rapid development. Later it can be moved to a standalone git repo for sharing.

---

# Part 2 — Home Assistant value sync (approach #2b)

Part 1 (the `midi` component: receive/parse/send, number/switch/sensor/binary_sensor, throttled
publish) is **done**. Part 2 adds the **surface ↔ HA sync** layer. Full rationale, measurements,
and alternatives are in `midi/docs/`:
- `sync-approaches-overview.md` — decision index (why #2b).
- `surface-sync-direct.md` — the direct approach + the `ha_sync` decorator.
- `sync-approach-1-custom-integration.md` — the rejected-for-now central-HA alternative.
- `bcf2000-snapshot-resync.md` — motorized-fader firmware module (authority + reconcile).

## Chosen architecture

- **The HA entity (light / media_player) is the source of truth.** Every surface/indicator
  **commands** it and **follows** it; followers track the entity, not the source, so Zigbee / UI /
  app / automations compose for free.
- **Sync lives in the `midi` component first (lower risk).** A `sync:` block on the `midi` `number`
  platform adds follow + command + guard + scale to that entity. Extracting a **generic standalone
  `ha_sync`** decorator (attaches to *any* `number`/`sensor` by id) is a **later, optional** refactor
  once the behaviour is proven on MIDI — we don't pay the generic-component complexity up front.
- **Measured basis:** the ESPHome API does ~58-59/s both directions (zero drops); the old HA
  automation engine capped ~6-12/s. So the logic moves onto the device, off the engine.
- **BCF faders AND encoders use the _absolute_ model** (encoder = "fader without a motor"; relative
  ring-decoupling isn't reliable on the BCF — see `surface-sync-direct.md` §4). `bcl_upload.py`
  already programs both as absolute, so no BCL change.

## What "sync" must do (the full set — original 3 bullets + what they implied)

1. **Command** (surface → entity), on physical move, with the loop guard so a follow-write never
   re-commands. *(bullet: "send when moving")*
2. **Follow** (entity → surface), set the motor/LED to the truth — **the other half**; *missing from
   the 3 bullets, now explicit.*
3. **Loop guard + "is being moved" signal** via one `following_` flag in C++: a number-change while
   `following_` is false ⇒ device/external ⇒ ACTIVE + command; the component's own follow-writes set
   the flag ⇒ ignored. Robust; no fragile YAML.
4. **State machine `IDLE↔ACTIVE`** — ACTIVE = recent device change. While ACTIVE: command live, and
   **gate incoming follow-writes** so the motor never fights the hand (*"ignore incoming while
   moving"* — distinct from reconcile). *(bullet: state machine)*
5. **Reconcile on quiet** (configurable `active_timeout`, ~300 ms). *(bullet: "reconcile after a
   short delay")* — reconcile cost differs by hardware:
   - **encoder (no motor):** silent LED-ring re-write — trivial, no snapshot.
   - **motorized fader:** snapshot **read-before-correct** to avoid audible hunting (Phase D).
6. **Throttle** the command stream (configurable interval, leading + **guaranteed trailing/last
   value**); optionally throttle the follow→motor direction too. *(bullet: throttle)*
7. **Scaling / range / on-off** mapping (0-127 ↔ 0-255; value 0 ⇒ `light.turn_off`). *Missing from
   the 3 bullets.*
8. **Resync on (re)connect / boot** — re-fetch the truth and re-assert surfaces. *Missing.*
9. **Per-device prerequisite:** "Allow the device to perform Home Assistant actions"
   (`allow_service_calls`) must be enabled per controller (already on for `midi2`). *Missing.*
10. **Migration:** remove the 3 live HA mirror automations and wire `ha_sync` instead. *Missing.*

## Implementation phases

> **Status (2026-06-30): Phases A, B, C, E DONE; F units DONE (hardware pending); D DEFERRED.**
>
> Implemented this pass:
> - **`SyncEngine`** (`components/midi/sync_engine.h`) — pure, host-testable: absolute
>   scaling (A), leading+trailing command throttle (B), `IDLE↔ACTIVE` state machine with
>   follow-gating + read-before-correct-lite reconcile (C). 13 GoogleTests
>   (`tests/test_sync_engine.cpp`), all green.
> - **`sync:` block** on the `midi` `number` platform (`number/__init__.py` +
>   `MidiNumber`): `entity_id`, `attribute` (default `brightness`), `source_range`
>   (default = number min/max), `target_range` (default `[0,255]`), `mode` (`absolute`),
>   `command_throttle` (100 ms), `active_timeout` (300 ms), `reconcile_threshold` (1).
>   `cv.requires_component("api")` + `cg.add_define(USE_API_HOMEASSISTANT_STATES/SERVICES)`.
> - **Follow/command/apply wiring** — `subscribe_home_assistant_state` (bare state +
>   brightness attr) → `engine.notify_follow`; physical CC / UI write → `engine.notify_device`;
>   `engine.poll()` each loop drives `light.turn_on/off` (command) and the motor/ring (apply).
>   No fragile `following_` flag: physical input (`handle_message`), HA write (`control`), and
>   engine follow-write (`apply_surface_`) are three distinct entry points, so loop avoidance is
>   structural. The BCF "no motor echo" behaviour means a follow-write produces no incoming CC.
> - **Migration (E):** the 3 live HA mirror automations (`midi_surface_office_ceiling_light`,
>   `midi_fader_1_office_ceiling_light`, `office_ceiling_light_midi_surfaces`) were removed from
>   the live HA instance; `midi2.yaml` Fader 1 (CC 1) + Knob G1.1 (CC 11) now sync to
>   `light.office_ceiling_2_office_ceiling_light` on-device. Resync-on-connect comes free:
>   subscriptions persist in `state_subs_` and HA re-sends state on every (re)connect → the
>   follow path re-asserts the surface while IDLE.
> - Full `midi2.yaml` compiles on ESP32-C6 (esp-idf); 40/40 GoogleTests green.
>
> **Still required (hardware, by the user):** flash `midi2` and verify both directions for the
> failing-before scenarios (knob-then-fader, continuous wiggle, two surfaces, external Zigbee/UI
> change). Confirm `allow_service_calls` ("Allow the device to perform Home Assistant actions")
> is enabled for `midi2` (it was already on for the old automations' service calls).
>
> **Phase D DEFERRED** (intentionally, per the doc's own gate): the SysEx Data-Request command
> byte is **unconfirmed** (`bcf2000-snapshot-resync.md` §3/§6 — needs the §23.4 byte + an
> on-unit check that the snapshot moves no motor). The Phase-C reconcile already fully covers
> encoders (silent LED re-write) and covers faders with the documented ±1 nudge tradeoff; the
> snapshot read-before-correct is only worth adding "if drift proves real." Implementing it blind
> would ship an unverified SysEx command against hardware — out of scope until the byte is
> confirmed on the unit.


- **Phase A — `sync:` on the `midi` number + absolute bidirectional sync.**
  Extend the `midi` `number` platform (schema in `number/__init__.py` + `MidiNumber` C++) with a
  `sync:` block — **no new component yet.** Per-link config:
  `{ entity: <light>, source_range: [0, 127], target_attr: brightness, mode: absolute }`.
  C++: `subscribe_home_assistant_state(entity)` → follow (guarded by `following_`); on physical
  change → command via HA service call (when not `following_`); scaling + on/off. **Accept:** one
  fader↔light mapping works both directions via the component alone (its HA mirror automation
  retired); verified on hardware.

- **Phase B — configurable throttle on the command direction.**
  Reuse the `PublishThrottle` leading+trailing pattern; `command_throttle: 100ms` (per-link or
  global), final value guaranteed to land. **Optional** `follow_throttle` (default on, ~50-100 ms,
  trailing-guaranteed) — *motorized outputs only*, for glide/quiet not correctness; pointless for
  LED rings, so off there. **Accept:** a fast sweep emits ≤ configured rate and the resting value
  always lands; GoogleTest unit test.

- **Phase C — `IDLE↔ACTIVE` state machine (send-when-moving + gate + reconcile).**
  ACTIVE on device-originated change; while ACTIVE command live + **suppress incoming follow-writes**;
  after `active_timeout` (configurable) → IDLE → reconcile. Encoder reconcile = silent re-write.
  **Accept:** moving a fader drives the light live, HA writes during the move don't fight the hand,
  and on release it reconciles to the truth; state-machine unit tests.

- **Phase D — motorized-fader reconcile = snapshot read-before-correct (optional; only if drift is real).**
  In the `midi` component, invoked on the reconcile step: SysEx Data
  Request → read positions → correct only if `abs(actual-target) > THRESHOLD`; "expecting snapshot"
  window so the reply burst isn't read as user moves. Per `bcf2000-snapshot-resync.md`.
  **Accept:** idle reconcile causes no audible hunting when already aligned.

- **Phase E — resync-on-connect + migration + docs.**
  Re-assert surfaces from the truth on API (re)connect/boot. Remove the 3 live HA mirror automations;
  wire all mappings via `ha_sync` in `midi2.yaml`; confirm `allow_service_calls` per device. Update
  README + the `midi/docs/` set; document the per-device toggle and "how to add a mapping".

- **Phase F — verification.**
  GoogleTest units (throttle last-value, state-machine transitions/gate/reconcile decision, scaling,
  loop guard). Hardware verification with the ESP-log + HA-trace capture for the scenarios that
  failed before: knob-then-fader, continuous wiggle, two surfaces, external (Zigbee/UI) change.

## Scope notes
- The sync feature is **MIDI-specific in Part 2** (a `sync:` block on the `midi` number), targeting
  the **BCF absolute numbers** (faders + encoders) + buttons. Extracting a **generic `ha_sync`**
  decorator (any `number`/`sensor`) is a later refactor — and before doing that, check HACS for an
  existing HA↔ESPHome bridge.
- The **relative/diff** path (native GPIO encoders, separate ring) is for the **non-MIDI fleet** —
  out of scope here (`surface-sync-direct.md` §5).
