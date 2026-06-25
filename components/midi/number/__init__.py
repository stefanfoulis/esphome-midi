import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import number
from esphome.const import (
    CONF_CHANNEL,
    CONF_MAX_VALUE,
    CONF_MIN_VALUE,
    CONF_STEP,
)

from .. import CONF_MIDI_ID, MidiComponent, midi_ns

DEPENDENCIES = ["midi"]

MidiNumber = midi_ns.class_("MidiNumber", number.Number)

CONF_CONTROL_CHANGE = "control_change"

CONFIG_SCHEMA = number.number_schema(MidiNumber).extend(
    {
        cv.GenerateID(CONF_MIDI_ID): cv.use_id(MidiComponent),
        cv.Required(CONF_CONTROL_CHANGE): cv.int_range(min=0, max=127),
        cv.Optional(CONF_CHANNEL, default=1): cv.int_range(min=1, max=16),
        cv.Optional(CONF_MIN_VALUE, default=0): cv.float_,
        cv.Optional(CONF_MAX_VALUE, default=127): cv.float_,
        cv.Optional(CONF_STEP, default=1): cv.positive_float,
    }
)


async def to_code(config):
    var = await number.new_number(
        config,
        min_value=config[CONF_MIN_VALUE],
        max_value=config[CONF_MAX_VALUE],
        step=config[CONF_STEP],
    )

    paren = await cg.get_variable(config[CONF_MIDI_ID])
    cg.add(var.set_parent(paren))
    cg.add(var.set_control_change(config[CONF_CONTROL_CHANGE]))
    cg.add(var.set_channel(config[CONF_CHANNEL]))
    cg.add(paren.register_message_listener(var))
