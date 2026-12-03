import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import uart
from esphome.const import CONF_CHANNEL, CONF_ID

DEPENDENCIES = ["uart"]
MULTI_CONF = False

midi_ns = cg.esphome_ns.namespace("midi")
MidiComponent = midi_ns.class_("MidiComponent", cg.Component, uart.UARTDevice)

CONF_MIDI_ID = "midi_id"
CONF_ACTIVE_SENSING_TIMEOUT = "active_sensing_timeout"
CONF_PUBLISH_THROTTLE = "publish_throttle"


def validate_channel(value):
    """Accept 1–16 (specific channel) or 'all'/'omni' (OMNI mode = 0 internally)."""
    if isinstance(value, str) and value.lower() in ("all", "omni"):
        return 0
    value = cv.int_range(min=1, max=16)(value)
    return value  # store 1-indexed; C++ uses 0 for OMNI, 1-16 for specific


# Home Assistant action requests use ProgmemStringRef fields since 2026.11.0.
CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(MidiComponent),
            cv.GenerateID(uart.CONF_UART_ID): cv.use_id(uart.UARTComponent),
            cv.Optional(CONF_CHANNEL, default="all"): validate_channel,
            cv.Optional(CONF_ACTIVE_SENSING_TIMEOUT, default=0): cv.positive_int,
            cv.Optional(
                CONF_PUBLISH_THROTTLE, default="50ms"
            ): cv.positive_time_period_milliseconds,
        }
    ).extend(cv.COMPONENT_SCHEMA),
    cv.require_esphome_version(2026, 11, 0),
)

# MIDI is fixed at 31250 baud, 8N1.
FINAL_VALIDATE_SCHEMA = uart.final_validate_device_schema(
    "midi", baud_rate=31250, data_bits=8, parity="NONE", stop_bits=1
)


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    await uart.register_uart_device(var, config)

    cg.add(var.set_channel(config[CONF_CHANNEL]))
    cg.add(var.set_active_sensing_timeout(config[CONF_ACTIVE_SENSING_TIMEOUT]))
    cg.add(var.set_publish_throttle(config[CONF_PUBLISH_THROTTLE].total_milliseconds))
