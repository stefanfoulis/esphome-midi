import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import number
from esphome.const import (
    CONF_CHANNEL,
    CONF_ENTITY_ID,
    CONF_MAX_VALUE,
    CONF_MIN_VALUE,
    CONF_STEP,
)

from .. import CONF_MIDI_ID, MidiComponent, midi_ns

DEPENDENCIES = ["midi"]

MidiNumber = midi_ns.class_("MidiNumber", number.Number)

CONF_CONTROL_CHANGE = "control_change"

# --- sync: block (Part 2 — surface <-> HA entity sync) -----------------------
CONF_SYNC = "sync"
CONF_ATTRIBUTE = "attribute"
CONF_SOURCE_RANGE = "source_range"
CONF_TARGET_RANGE = "target_range"
CONF_MODE = "mode"
CONF_COMMAND_THROTTLE = "command_throttle"
CONF_ACTIVE_TIMEOUT = "active_timeout"
CONF_RECONCILE_THRESHOLD = "reconcile_threshold"
CONF_ON_OFF = "on_off"


def _range_2(value):
    value = cv.ensure_list(cv.float_)(value)
    if len(value) != 2:
        raise cv.Invalid("range must be a list of exactly two numbers [min, max]")
    if value[0] == value[1]:
        raise cv.Invalid("range min and max must differ")
    return value


def _light_entity(value):
    value = cv.entity_id(value)
    if value.split(".", 1)[0] != "light":
        raise cv.Invalid(
            "sync currently supports only light entities (turn_on/turn_off + brightness)"
        )
    return value


# Sync drives HA service calls and follows HA state, so it needs the api
# component with both features. requires_component fails clearly at validate
# time if `api:` is missing.
SYNC_SCHEMA = cv.Schema(
    {
        cv.Required(CONF_ENTITY_ID): cv.All(_light_entity, cv.requires_component("api")),
        cv.Optional(CONF_ATTRIBUTE, default="brightness"): cv.string,
        cv.Optional(CONF_SOURCE_RANGE): _range_2,
        cv.Optional(CONF_TARGET_RANGE, default=[0, 255]): _range_2,
        cv.Optional(CONF_MODE, default="absolute"): cv.one_of(
            "absolute", lower=True
        ),
        cv.Optional(
            CONF_COMMAND_THROTTLE, default="100ms"
        ): cv.positive_time_period_milliseconds,
        cv.Optional(
            CONF_ACTIVE_TIMEOUT, default="300ms"
        ): cv.positive_time_period_milliseconds,
        cv.Optional(CONF_RECONCILE_THRESHOLD, default=1.0): cv.positive_float,
        # Default depends on `attribute` (True for brightness) — resolved in to_code.
        cv.Optional(CONF_ON_OFF): cv.boolean,
    }
)

CONFIG_SCHEMA = number.number_schema(MidiNumber).extend(
    {
        cv.GenerateID(CONF_MIDI_ID): cv.use_id(MidiComponent),
        cv.Required(CONF_CONTROL_CHANGE): cv.int_range(min=0, max=127),
        cv.Optional(CONF_CHANNEL, default=1): cv.int_range(min=1, max=16),
        cv.Optional(CONF_MIN_VALUE, default=0): cv.float_,
        cv.Optional(CONF_MAX_VALUE, default=127): cv.float_,
        cv.Optional(CONF_STEP, default=1): cv.positive_float,
        cv.Optional(CONF_SYNC): SYNC_SCHEMA,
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

    if CONF_SYNC in config:
        sync = config[CONF_SYNC]
        # Enable the two API features the sync code paths depend on.
        cg.add_define("USE_API_HOMEASSISTANT_STATES")
        cg.add_define("USE_API_HOMEASSISTANT_SERVICES")

        cg.add(var.set_sync_entity(sync[CONF_ENTITY_ID]))
        cg.add(var.set_sync_attribute(sync[CONF_ATTRIBUTE]))
        # on_off: brightness gets turn_off-at-0 + follow-to-0-when-off; other
        # attributes (color temp) always turn_on and hold position when off.
        on_off = sync.get(CONF_ON_OFF, sync[CONF_ATTRIBUTE] == "brightness")
        cg.add(var.set_sync_on_off(on_off))

        # Source range defaults to the number's own min/max (it IS the surface).
        src = sync.get(CONF_SOURCE_RANGE, [config[CONF_MIN_VALUE], config[CONF_MAX_VALUE]])
        cg.add(var.set_sync_source_range(src[0], src[1]))
        tgt = sync[CONF_TARGET_RANGE]
        cg.add(var.set_sync_target_range(tgt[0], tgt[1]))

        cg.add(var.set_sync_command_throttle(sync[CONF_COMMAND_THROTTLE].total_milliseconds))
        cg.add(var.set_sync_active_timeout(sync[CONF_ACTIVE_TIMEOUT].total_milliseconds))
        cg.add(var.set_sync_reconcile_threshold(sync[CONF_RECONCILE_THRESHOLD]))
