import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import switch
from esphome.const import CONF_CHANNEL, CONF_ENTITY_ID

from .. import CONF_MIDI_ID, MidiComponent, midi_ns

DEPENDENCIES = ["midi"]

MidiSwitch = midi_ns.class_("MidiSwitch", switch.Switch)

CONF_CONTROL_CHANGE = "control_change"
CONF_SYNC = "sync"
CONF_GROUP_LEADER = "group_leader"
CONF_GROUP_MEMBER = "group_member"
CONF_RESUME_ON_JOIN = "resume_on_join"


def _bound_entity(value):
    value = cv.entity_id(value)
    if value.split(".", 1)[0] not in ("light", "media_player"):
        raise cv.Invalid(
            "entity_id must be a light (toggle) or media_player (play/pause)"
        )
    return value


def _media_entity(value):
    value = cv.entity_id(value)
    if value.split(".", 1)[0] != "media_player":
        raise cv.Invalid("group_leader/group_member must be media_player entities")
    return value


def _validate_sync(sync):
    is_light = CONF_ENTITY_ID in sync
    is_group = CONF_GROUP_LEADER in sync or CONF_GROUP_MEMBER in sync
    if is_light == is_group:
        raise cv.Invalid(
            "sync needs exactly one form: `entity_id:` (light toggle) OR "
            "`group_leader:` + `group_member:` (channel matrix)"
        )
    if is_group and not (CONF_GROUP_LEADER in sync and CONF_GROUP_MEMBER in sync):
        raise cv.Invalid("group sync needs both group_leader and group_member")
    return sync


# Button <-> HA binding. Three forms:
#   entity_id: light.x                      -> press toggles the light; LED = light state
#   entity_id: media_player.channel_1       -> press = play/pause; LED = playing
#   group_leader: media_player.channel_1    -> press (un)assigns group_member to the
#   group_member: media_player.voice_kitchen   channel; LED = membership in group_members
SYNC_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.Optional(CONF_ENTITY_ID): cv.All(_bound_entity, cv.requires_component("api")),
            cv.Optional(CONF_GROUP_LEADER): cv.All(_media_entity, cv.requires_component("api")),
            cv.Optional(CONF_GROUP_MEMBER): _media_entity,
            # Group kind: wake a paused channel after joining (MA pauses a
            # group when its last member leaves).
            cv.Optional(CONF_RESUME_ON_JOIN, default=False): cv.boolean,
        }
    ),
    _validate_sync,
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
        sync = config[CONF_SYNC]
        cg.add_define("USE_API_HOMEASSISTANT_STATES")
        cg.add_define("USE_API_HOMEASSISTANT_SERVICES")
        # Action responses let ActionCheck (action_check.h) tell whether HA
        # actually accepts this device's actions (see ha_actions.h).
        cg.add_define("USE_API_HOMEASSISTANT_ACTION_RESPONSES")
        if CONF_GROUP_LEADER in sync:
            cg.add(var.set_sync_group(sync[CONF_GROUP_LEADER], sync[CONF_GROUP_MEMBER]))
            if sync[CONF_RESUME_ON_JOIN]:
                cg.add(var.set_sync_resume_on_join(True))
        else:
            cg.add(var.set_sync_entity(sync[CONF_ENTITY_ID]))
            if sync[CONF_ENTITY_ID].split(".", 1)[0] == "media_player":
                cg.add(var.set_sync_playback(True))
