import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import sensor
from esphome.const import CONF_CHANNEL, CONF_ID

from .. import midi_ns, MidiComponent, CONF_MIDI_ID

DEPENDENCIES = ["midi"]

MidiSensor = midi_ns.class_("MidiSensor", sensor.Sensor)

CONF_CONTROL_CHANGE = "control_change"

CONFIG_SCHEMA = sensor.sensor_schema(
    MidiSensor,
    accuracy_decimals=0,
    state_class="measurement",
).extend(
    {
        cv.GenerateID(CONF_MIDI_ID): cv.use_id(MidiComponent),
        cv.Required(CONF_CONTROL_CHANGE): cv.int_range(min=0, max=127),
        cv.Optional(CONF_CHANNEL): cv.int_range(min=1, max=16),
    }
)


async def to_code(config):
    var = await sensor.new_sensor(config)

    paren = await cg.get_variable(config[CONF_MIDI_ID])
    cg.add(var.set_control_change(config[CONF_CONTROL_CHANGE]))
    if CONF_CHANNEL in config:
        cg.add(var.set_channel(config[CONF_CHANNEL]))
    cg.add(paren.register_message_listener(var))
