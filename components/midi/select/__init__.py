import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import select
from esphome.const import CONF_OPTIONS, CONF_TYPE

from .. import CONF_MIDI_ID, MidiComponent, midi_ns

DEPENDENCIES = ["midi"]

MidiSelect = midi_ns.class_("MidiSelect", select.Select, cg.Component)
MidiSelectType = midi_ns.enum("MidiSelectType", is_class=True)

MIDI_SELECT_TYPES = {
    "active_preset": MidiSelectType.ACTIVE_PRESET,
    "startup_preset": MidiSelectType.STARTUP_PRESET,
}

# Memory presets a B-Control has.
MAX_MEMORY_PRESET = 32


def validate_select(config):
    options = config[CONF_OPTIONS]
    if len(set(options)) != len(options):
        raise cv.Invalid("options must be unique", path=[CONF_OPTIONS])
    if config[CONF_TYPE] == "active_preset":
        if len(options) > MAX_MEMORY_PRESET:
            raise cv.Invalid(
                f"active_preset takes at most {MAX_MEMORY_PRESET} options "
                f"(one per memory preset)",
                path=[CONF_OPTIONS],
            )
    elif len(options) < 2:
        raise cv.Invalid(
            "startup_preset needs at least two options: the first one is "
            "'last used', the rest are memory presets 1, 2, …",
            path=[CONF_OPTIONS],
        )
    elif len(options) > MAX_MEMORY_PRESET + 1:
        raise cv.Invalid(
            f"startup_preset takes at most {MAX_MEMORY_PRESET + 1} options: "
            f"'last used' plus one per memory preset",
            path=[CONF_OPTIONS],
        )
    return config


# Memory preset pickers. Options map positionally onto the surface's memory
# presets:
#   active_preset:  options[i] = memory preset i+1 (the live layout)
#   startup_preset: options[0] = last used, options[i] = memory preset i
CONFIG_SCHEMA = cv.All(
    select.select_schema(MidiSelect)
    .extend(
        {
            cv.GenerateID(CONF_MIDI_ID): cv.use_id(MidiComponent),
            cv.Required(CONF_TYPE): cv.enum(MIDI_SELECT_TYPES, lower=True),
            cv.Required(CONF_OPTIONS): cv.All(
                cv.ensure_list(cv.string_strict), cv.Length(min=1)
            ),
        }
    )
    .extend(cv.COMPONENT_SCHEMA),
    validate_select,
)


async def to_code(config):
    var = await select.new_select(config, options=config[CONF_OPTIONS])
    await cg.register_component(var, config)

    paren = await cg.get_variable(config[CONF_MIDI_ID])
    cg.add(var.set_parent(paren))
    cg.add(var.set_select_type(config[CONF_TYPE]))
    cg.add(paren.register_preset_listener(var))
