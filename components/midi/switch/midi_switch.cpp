#include "midi_switch.h"
#include "../midi_component.h"
#include "../ha_actions.h"
#include "../group_membership.h"

#include "esphome/core/defines.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"

#ifdef USE_API
#include "esphome/components/api/api_server.h"
#endif

namespace esphome::midi {

static const char *const TAG = "midi.switch";

// Gap between unjoin and join on a channel move: the unjoin must be processed
// by HA/MA first, otherwise the join lands while the player is still in the
// old group and the pair can race into "unjoined from the new group". 500ms
// gives MA headroom even when rapid presses queue several unjoins.
static const uint32_t MOVE_JOIN_DELAY_MS = 500;
// After a press, force-write the last known membership truth to the LED —
// long enough for the join + MA's group_members echo to land first.
static const uint32_t TRUTH_ASSERT_DELAY_MS = 2000;
// Same idea for the option kind, where only the HA round-trip has to fit.
static const uint32_t OPTION_ASSERT_DELAY_MS = 1000;

void MidiSwitch::write_state(bool state) {
  if (this->sync_select_) {
    // HA switching this on selects the option; switching it off means nothing
    // to a selector (an option cannot be deselected), so that only writes the
    // known truth back to the LED.
    if (state) {
      this->command_(true);
      this->force_apply_(true);
    } else {
      this->force_apply_(this->have_truth_ && this->truth_on_);
    }
    return;
  }
  // A write from HA (UI toggle / automation). Drive the LED + state, and
  // command the bound light / group membership (the switch entity IS the
  // button).
  if (this->parent_ != nullptr) {
    this->parent_->send_control_change(this->channel_, this->cc_, state ? 127 : 0);
  }
  this->publish_state(state);
  if (this->has_sync_)
    this->command_(state);
}

void MidiSwitch::command_(bool on) {
#ifdef USE_API_HOMEASSISTANT_SERVICES
  if (this->sync_select_) {
    ha_select_option(this->sync_entity_, this->sync_option_);
    // Selecting the option that is already active changes no state, so no
    // follow arrives to correct an LED the press got wrong. Re-assert the
    // known truth once the call has had time to land.
    this->command_at_ = millis();
    this->assert_rearmed_ = false;
    this->pending_assert_ = true;
    this->pending_assert_at_ = millis() + OPTION_ASSERT_DELAY_MS;
    return;
  }
  if (!this->sync_group_) {
    if (this->sync_playback_) {
      // Play/pause button: the toggleon CC already encodes the desired state.
      if (on) {
        ha_media_play(this->sync_entity_);
      } else {
        ha_media_pause(this->sync_entity_);
      }
    } else {
      ha_light_on_off(this->sync_entity_, on);
    }
    return;
  }
  // Every group command for this player supersedes any deferred join/play
  // held by any OTHER matrix button — last press wins. The presser is
  // excluded: its own pending state is set below.
  if (this->parent_ != nullptr)
    this->parent_->cancel_group_commands(this->sync_member_, this);
  this->intent_on_ = on;
  if (on) {
    // Channel assign / move: detach from any current group first, then join
    // the target channel once the unjoin has settled.
    ha_media_unjoin(this->sync_member_);
    this->pending_join_ = true;
    this->pending_join_at_ = millis() + MOVE_JOIN_DELAY_MS;
  } else {
    // Unassign: just detach; drop a not-yet-fired join from a re-press.
    this->pending_join_ = false;
    this->pending_play_ = false;
    ha_media_unjoin(this->sync_member_);
  }
  // Pending indicator: blink until truth confirms the intent (or the assert
  // below settles it). First toggle fires on the next loop.
  this->blink_ = true;
  this->blink_next_at_ = millis();
  // Heal the LED if the command ends up changing nothing. Freshness reference
  // for the assert: only truth received after this moment may be asserted.
  this->command_at_ = millis();
  this->assert_rearmed_ = false;
  this->pending_assert_ = true;
  this->pending_assert_at_ = millis() + TRUTH_ASSERT_DELAY_MS;
#else
  ESP_LOGW(TAG, "sync command requires api: homeassistant_services");
#endif
}

void MidiSwitch::cancel_group_command(const std::string &member) {
  if (!this->sync_group_ || this->sync_member_ != member)
    return;
  // Another button took over this player. Drop everything in flight and
  // optimistically clear the LED right away (the old row going dark is the
  // immediate feedback for a channel move); the truth re-assert below brings
  // it back if the takeover ends up not happening.
  this->pending_join_ = false;
  this->pending_play_ = false;
  this->blink_ = false;
  this->force_apply_(false);
  this->command_at_ = millis();  // freshness reference: the takeover moment
  this->assert_rearmed_ = false;
  this->pending_assert_ = true;
  this->pending_assert_at_ = millis() + TRUTH_ASSERT_DELAY_MS;
}

void MidiSwitch::send_join_() {
#ifdef USE_API_HOMEASSISTANT_SERVICES
  ha_media_join(this->sync_entity_, this->sync_member_);
#endif
}

void MidiSwitch::send_play_() {
#ifdef USE_API_HOMEASSISTANT_SERVICES
  ha_media_play(this->sync_entity_);
#endif
}

void MidiSwitch::on_leader_state_(const std::string &state) {
  this->leader_paused_ = (state == "paused");
}

void MidiSwitch::apply_follow_(bool on) {
  if (this->follow_synced_ && this->state == on)
    return;  // already aligned — skip the redundant LED write
  this->force_apply_(on);
}

void MidiSwitch::force_apply_(bool on) {
  this->follow_synced_ = true;
  // Follow-write: LED + state only, never a command (no loop; the BCF sets its
  // internal toggle state from the incoming CC and does not echo it).
  if (this->parent_ != nullptr) {
    this->parent_->send_control_change(this->channel_, this->cc_, on ? 127 : 0);
  }
  this->publish_state(on);
}

void MidiSwitch::on_follow_state_(const std::string &state) {
  if (this->sync_select_) {
    // A selector's state is its active option; anything else — including
    // unavailable/unknown — means this button's option is not active.
    this->have_truth_ = true;
    this->truth_on_ = (state == this->sync_option_);
    this->truth_at_ = millis();
    this->pending_assert_ = false;  // fresh truth makes the re-assert moot
    this->apply_follow_(this->truth_on_);
    return;
  }
  if (this->sync_playback_) {
    // LED = actively playing. buffering is a transient playing state; paused/
    // idle/off/standby are all "not playing"; unknown/unavailable: no change.
    if (state == "playing" || state == "buffering") {
      this->apply_follow_(true);
    } else if (state == "paused" || state == "idle" || state == "off" || state == "standby") {
      this->apply_follow_(false);
    }
    return;
  }
  if (state == "on") {
    this->apply_follow_(true);
  } else if (state == "off") {
    this->apply_follow_(false);
  }
  // unknown / unavailable: leave the LED alone
}

void MidiSwitch::on_follow_members_(const std::string &members_repr) {
  // Empty payload (attribute briefly absent) is a valid "not a member".
  this->membership_ = group_contains(members_repr, this->sync_member_);
  this->have_truth_ = true;  // truth is defined once membership is known
  this->update_truth_();
}

void MidiSwitch::on_member_queue_(const std::string &queue) {
  this->member_queue_ = queue;
  this->update_truth_();
}

void MidiSwitch::on_leader_queue_(const std::string &queue) {
  this->leader_queue_ = queue;
  this->update_truth_();
}

void MidiSwitch::update_truth_() {
  if (!this->have_truth_)
    return;  // queue attrs may arrive before the first membership push
  // Hybrid truth: membership (slow assignment signal) vetoed by the player's
  // own active_queue (fast signal) when a DIFFERENT sync group claims it —
  // that veto kills the "old channel re-lights on stale membership" artifact
  // without waiting out MA's lazy old-group reporting.
  const bool on = group_led_truth(this->membership_, this->member_queue_, this->leader_queue_);
  this->truth_on_ = on;
  this->truth_at_ = millis();
  if (this->blink_) {
    // Waiting for confirmation: only a truth matching the intent ends the
    // blink (inputs also change for OTHER columns' moves). A non-matching
    // truth keeps blinking until it matches or the assert deadline settles it.
    if (on == this->intent_on_) {
      this->blink_ = false;
      this->pending_assert_ = false;
      this->force_apply_(on);
    }
    return;
  }
  // Not blinking: fresh truth disarms the assert (no redundant force-write).
  this->pending_assert_ = false;
  this->apply_follow_(on);
}

void MidiSwitch::setup_sync() {
  if (!this->has_sync_)
    return;
#ifdef USE_API_HOMEASSISTANT_STATES
  if (this->sync_group_) {
    // Hybrid LED truth inputs: the channel's member list (assignment), plus
    // both active_queue ids for the fast "claimed by another channel" veto.
    api::global_api_server->subscribe_home_assistant_state(
        this->sync_entity_, optional<std::string>(std::string("group_members")),
        [this](StringRef value) { this->on_follow_members_(value.str()); });
    api::global_api_server->subscribe_home_assistant_state(
        this->sync_member_, optional<std::string>(std::string("active_queue")),
        [this](StringRef value) { this->on_member_queue_(value.str()); });
    api::global_api_server->subscribe_home_assistant_state(
        this->sync_entity_, optional<std::string>(std::string("active_queue")),
        [this](StringRef value) { this->on_leader_queue_(value.str()); });
    if (this->resume_on_join_) {
      // Track the channel's play state so a join can wake a paused channel.
      api::global_api_server->subscribe_home_assistant_state(
          this->sync_entity_, optional<std::string>(),
          [this](StringRef state) { this->on_leader_state_(state.str()); });
    }
    ESP_LOGCONFIG(TAG, "  Sync: '%s' in group '%s'", this->sync_member_.c_str(), this->sync_entity_.c_str());
  } else {
    api::global_api_server->subscribe_home_assistant_state(
        this->sync_entity_, optional<std::string>(),
        [this](StringRef state) { this->on_follow_state_(state.str()); });
    if (this->sync_select_) {
      ESP_LOGCONFIG(TAG, "  Sync: following '%s' == '%s'", this->sync_entity_.c_str(), this->sync_option_.c_str());
    } else {
      ESP_LOGCONFIG(TAG, "  Sync: following '%s'", this->sync_entity_.c_str());
    }
  }
#else
  ESP_LOGW(TAG, "sync requires api: homeassistant_states");
#endif
}

}  // namespace esphome::midi
