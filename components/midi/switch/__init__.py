import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import switch
from esphome.const import CONF_CHANNEL, CONF_ENTITY_ID

from .. import CONF_MIDI_ID, MidiComponent, midi_ns

DEPENDENCIES = ["midi"]

MidiSwitch = midi_ns.class_("MidiSwitch", switch.Switch)

CONF_CONTROL_CHANGE = "control_change"
CONF_SYNC = "sync"


def _light_entity(value):
    value = cv.entity_id(value)
    if value.split(".", 1)[0] != "light":
        raise cv.Invalid("sync currently supports only light entities (turn_on/turn_off)")
    return value


# Button <-> light binding: press commands light.turn_on/off; the light's state
# drives the LED. Needs the api component (validated at config time).
SYNC_SCHEMA = cv.Schema(
    {
        cv.Required(CONF_ENTITY_ID): cv.All(_light_entity, cv.requires_component("api")),
    }
)

CONFIG_SCHEMA = switch.switch_schema(MidiSwitch, default_restore_mode="DISABLED").extend(
    {
        cv.GenerateID(CONF_MIDI_ID): cv.use_id(MidiComponent),
        cv.Required(CONF_CONTROL_CHANGE): cv.int_range(min=0, max=127),
        cv.Optional(CONF_CHANNEL, default=1): cv.int_range(min=1, max=16),
        cv.Optional(CONF_SYNC): SYNC_SCHEMA,
    }
)


async def to_code(config):
    var = await switch.new_switch(config)

    paren = await cg.get_variable(config[CONF_MIDI_ID])
    cg.add(var.set_parent(paren))
    cg.add(var.set_control_change(config[CONF_CONTROL_CHANGE]))
    cg.add(var.set_channel(config[CONF_CHANNEL]))
    cg.add(paren.register_message_listener(var))

    if CONF_SYNC in config:
        cg.add_define("USE_API_HOMEASSISTANT_STATES")
        cg.add_define("USE_API_HOMEASSISTANT_SERVICES")
        cg.add(var.set_sync_entity(config[CONF_SYNC][CONF_ENTITY_ID]))
