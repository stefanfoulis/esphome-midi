import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import binary_sensor
from esphome.const import CONF_CHANNEL, CONF_ID, CONF_TYPE

from .. import midi_ns, MidiComponent, CONF_MIDI_ID
CONF_NOTE = "note"
CONF_CONTROL_CHANGE = "control_change"


DEPENDENCIES = ["midi"]

MidiBinarySensor = midi_ns.class_("MidiBinarySensor", binary_sensor.BinarySensor)
MidiBinarySensorType = midi_ns.enum("MidiBinarySensorType")

MIDI_BINARY_SENSOR_TYPES = {
    "connection": MidiBinarySensorType.CONNECTION,
    "note": MidiBinarySensorType.NOTE,
    "control_change": MidiBinarySensorType.CONTROL_CHANGE,
}


def validate_binary_sensor(config):
    if config[CONF_TYPE] == "note" and CONF_NOTE not in config:
        raise cv.Invalid("'note' is required when type is 'note'")
    if config[CONF_TYPE] == "connection" and CONF_NOTE in config:
        raise cv.Invalid("'note' is not used when type is 'connection'")
    if config[CONF_TYPE] == "control_change" and CONF_CONTROL_CHANGE not in config:
        raise cv.Invalid("'control_change' is required when type is 'control_change'")
    return config


CONFIG_SCHEMA = cv.All(
    binary_sensor.binary_sensor_schema(MidiBinarySensor).extend(
        {
            cv.GenerateID(CONF_MIDI_ID): cv.use_id(MidiComponent),
            cv.Optional(CONF_TYPE, default="connection"): cv.enum(
                MIDI_BINARY_SENSOR_TYPES, lower=True
            ),
            cv.Optional(CONF_NOTE): cv.int_range(min=0, max=127),
            cv.Optional(CONF_CONTROL_CHANGE): cv.int_range(min=0, max=127),
            cv.Optional(CONF_CHANNEL): cv.int_range(min=1, max=16),
        }
    ),
    validate_binary_sensor,
)


async def to_code(config):
    var = await binary_sensor.new_binary_sensor(config)

    paren = await cg.get_variable(config[CONF_MIDI_ID])
    cg.add(var.set_sensor_type(config[CONF_TYPE]))
    if CONF_NOTE in config:
        cg.add(var.set_note(config[CONF_NOTE]))
    if CONF_CONTROL_CHANGE in config:
        cg.add(var.set_control_change(config[CONF_CONTROL_CHANGE]))
    if CONF_CHANNEL in config:
        cg.add(var.set_channel(config[CONF_CHANNEL]))
    cg.add(paren.register_message_listener(var))
    cg.add(paren.register_connection_listener(var))
