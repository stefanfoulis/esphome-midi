#pragma once

#include <string>
#include "esphome/components/switch/switch.h"
#include "../midi_component.h"
#include "../publish_throttle.h"

namespace esphome::midi {

/// Bidirectional MIDI Control Change <-> ESPHome Switch (on/off).
///
/// Receive: incoming CC matching cc_ + channel_ sets state (>= 64 = on).
/// Send:    HA toggling the switch transmits CC (on = 127, off = 0) to the
///          device, driving the physical button's LED. write_state() only fires
///          on HA/automation writes, so there is no receive->send loop.
///
/// Optional `sync:` — two kinds:
///
/// LIGHT (`entity_id:`): bind the button to a light.
///   Press: >= 64 -> light.turn_on, < 64 -> light.turn_off. The BCF buttons
///   are BCL `toggleon` (alternate 127/0) and incoming CC values set their
///   internal toggle state + LED — so the follow-writes keep the button's own
///   idea of the state aligned, and each press emits the correct *desired*
///   state (no blind toggle).
///   Follow: the light's on/off state drives the LED + switch state.
///
/// GROUP (`group_leader:` + `group_member:`): channel-matrix button — assign
/// `group_member` (a media player) to `group_leader`'s (a Music Assistant
/// group player / "channel") sync group.
///   Press ON:  unjoin(member), then join(leader, member) after a short delay
///              (the unjoin must land first so a channel switch is a clean
///              move; firing both at once races inside HA/MA).
///   Press OFF: unjoin(member) — the player syncs to nothing.
///   Follow: LED = `group_member` appears in `group_leader`'s `group_members`
///           attribute. Both rows' LEDs converge from MA truth, so switching
///           channels needs no cross-button coordination in firmware.
///
/// OPTION (`entity_id:` an input_select/select + `option:`): bind the button
/// to one option of a selector.
///   Press: select that option, whatever the CC value says — the BCF's
///          toggleon button sends 0 when it is pressed while lit, and
///          re-selecting the active option is still a valid press.
///   Follow: LED = the entity's state equals the option. Re-selecting the
///          active option changes no state, so the last known truth is
///          re-asserted to the LED shortly after every press.
/// Follow-writes never command; the BCF does not echo LED writes.
class MidiSwitch : public switch_::Switch, public MidiMessageListener {
 public:
  void set_parent(MidiComponent *parent) { this->parent_ = parent; }
  void set_control_change(uint8_t cc) { this->cc_ = cc; }
  void set_channel(uint8_t channel) { this->channel_ = channel; }  // 1-16

  void set_sync_entity(const std::string &entity) {
    this->sync_entity_ = entity;
    this->has_sync_ = true;
  }
  /// Playback kind (entity_id is a media_player): press = play/pause the
  /// player — CC >= 64 means "want playing" -> media_play, < 64 -> media_pause
  /// — and the LED follows `state == playing`. Because the LED write also sets
  /// the BCF's internal toggle state, a press always emits the correct
  /// *desired* state (LED on/playing -> press sends 0 -> pause).
  void set_sync_playback(bool v) { this->sync_playback_ = v; }
  void set_sync_group(const std::string &leader, const std::string &member) {
    this->sync_entity_ = leader;
    this->sync_member_ = member;
    this->sync_group_ = true;
    this->has_sync_ = true;
  }
  /// Option kind (entity_id is an input_select/select): press selects
  /// `option` on that entity; the LED follows `state == option`.
  void set_sync_option(const std::string &entity, const std::string &option) {
    this->sync_entity_ = entity;
    this->sync_option_ = option;
    this->sync_select_ = true;
    this->has_sync_ = true;
  }
  /// Group kind: after a join, if the channel is paused (e.g. MA paused it
  /// when its group emptied), send media_player.play — "tuning in wakes the
  /// channel".
  void set_sync_resume_on_join(bool v) { this->resume_on_join_ = v; }

  /// Another button just took over this player: drop deferred join/play, stop
  /// the pending blink, optimistically clear the LED and schedule a truth
  /// re-assert (heals if the takeover ends up failing). Defined in the .cpp.
  void cancel_group_command(const std::string &member) override;

  void handle_message(const MidiMessage &msg) override {
    if (msg.type == MidiMessageType::CONTROL_CHANGE && msg.data1 == this->cc_ &&
        msg.channel == this->channel_ - 1) {
      if (this->sync_select_) {
        // Any press selects the option; the toggle phase carries no meaning
        // here. Light the LED right away (the option is about to be the
        // active one) — the truth re-assert heals it if the call fails.
        this->command_(true);
        this->force_apply_(true);
        return;
      }
      bool on = msg.data2 >= 64;
      // While a change is in flight the blink writes scramble the BCF's
      // internal toggle phase, so the raw value is meaningless: a press during
      // the pending window always means "invert my current intent".
      if (this->sync_group_ && this->blink_)
        on = !this->intent_on_;
      this->throttle_.submit(on);
      if (this->has_sync_)
        this->command_(on);
    }
  }

  void resend_state() override {
    if (this->parent_ != nullptr) {
      this->parent_->send_control_change(this->channel_, this->cc_, this->state ? 127 : 0);
    }
  }

  // Subscribe to the bound entity (light state or leader group_members).
  // Defined in the .cpp where the API headers are available.
  void setup_sync() override;

  void set_publish_throttle(uint32_t interval_ms) override { this->throttle_.set_interval(interval_ms); }
  void loop_publish(uint32_t now_ms) override {
    bool out;
    if (this->throttle_.tick(now_ms, out))
      this->publish_state(out);
    // Deferred join of a channel move (see command_ in the .cpp).
    if (this->pending_join_ && static_cast<int32_t>(now_ms - this->pending_join_at_) >= 0) {
      this->pending_join_ = false;
      this->send_join_();
      if (this->resume_on_join_ && this->leader_paused_) {
        // Give MA time to apply the membership before resuming playback,
        // otherwise play can land on a still-empty group and re-pause.
        this->pending_play_ = true;
        this->pending_play_at_ = now_ms + 400;
      }
    }
    if (this->pending_play_ && static_cast<int32_t>(now_ms - this->pending_play_at_) >= 0) {
      this->pending_play_ = false;
      this->send_play_();
    }
    // Truth re-assert: a press whose command changed nothing (cancelled join,
    // rejected call) produces NO follow event, so the optimistic press-LED
    // would stay wrong forever. Force-write the last known truth once the
    // dust settles — but only truth RECEIVED AFTER the press: asserting
    // pre-press truth while MA's echo is still in flight (>2 s under churn)
    // would flip the LED backwards and then forwards again. With only stale
    // truth at the deadline, re-arm once (keep blinking — honestly still in
    // flight) and settle at the second deadline regardless.
    if (this->pending_assert_ && static_cast<int32_t>(now_ms - this->pending_assert_at_) >= 0) {
      // The option kind has no in-flight race to wait out: a selector answers
      // immediately or not at all, so its assert settles at the first
      // deadline with whatever truth is known.
      const bool fresh = this->sync_select_ || static_cast<int32_t>(this->truth_at_ - this->command_at_) >= 0;
      if (!fresh && !this->assert_rearmed_ && this->have_truth_) {
        this->assert_rearmed_ = true;
        this->pending_assert_at_ = now_ms + 2000;
      } else {
        this->pending_assert_ = false;
        this->blink_ = false;
        if (this->have_truth_)
          this->force_apply_(this->truth_on_);
      }
    }
    // Pending indicator: blink the LED (~2 Hz) while a group change is in
    // flight — from press until the group_members echo matches the intent or
    // the truth re-assert fires. LED only; the switch state holds the intent.
    if (this->blink_ && static_cast<int32_t>(now_ms - this->blink_next_at_) >= 0) {
      this->blink_state_ = !this->blink_state_;
      this->blink_next_at_ = now_ms + 250;
      if (this->parent_ != nullptr)
        this->parent_->send_control_change(this->channel_, this->cc_, this->blink_state_ ? 127 : 0);
    }
  }

 protected:
  // Defined in midi_switch.cpp where MidiComponent is a complete type.
  void write_state(bool state) override;

  // Sync internals (midi_switch.cpp).
  void command_(bool on);                ///< press -> light on/off or join/unjoin
  void send_join_();                     ///< deferred media_player.join
  void send_play_();                     ///< deferred media_player.play (resume)
  void on_follow_state_(const std::string &state);
  void on_follow_members_(const std::string &members_repr);
  void on_member_queue_(const std::string &queue);
  void on_leader_queue_(const std::string &queue);
  void on_leader_state_(const std::string &state);
  /// Recompute the hybrid LED truth (membership AND not claimed by another
  /// sync group) from the three inputs below and run the blink/apply logic.
  void update_truth_();
  void apply_follow_(bool on);           ///< LED + state, never commands (deduped)
  void force_apply_(bool on);            ///< LED + state, bypasses the dedupe

  MidiComponent *parent_{nullptr};
  uint8_t cc_{0};
  uint8_t channel_{1};  // 1-16
  PublishThrottle<bool> throttle_;

  bool has_sync_{false};
  bool sync_group_{false};
  bool sync_playback_{false};
  bool sync_select_{false};
  std::string sync_entity_;  // light/media_player/select entity, or group leader ("channel")
  std::string sync_member_;  // group kind: the player this button assigns
  std::string sync_option_;  // option kind: the option this button selects
  // Hybrid truth inputs (group kind): membership is the slow assignment
  // signal; the two active_queue values form the fast "claimed elsewhere"
  // veto (see group_membership.h::group_led_truth).
  bool membership_{false};
  std::string member_queue_;
  std::string leader_queue_;
  bool follow_synced_{false};  // first follow-write always asserts the LED
  bool resume_on_join_{false};
  bool leader_paused_{false};  // last seen channel state == "paused"
  bool pending_join_{false};
  uint32_t pending_join_at_{0};
  bool pending_play_{false};
  uint32_t pending_play_at_{0};
  bool pending_assert_{false};
  uint32_t pending_assert_at_{0};
  bool assert_rearmed_{false};  // stale-truth deadline already extended once
  bool have_truth_{false};      // a group_members follow has been seen
  bool truth_on_{false};        // last known membership truth
  uint32_t truth_at_{0};        // when the last follow was received
  uint32_t command_at_{0};      // when this button last commanded / was taken over
  // Pending indicator (group kind).
  bool blink_{false};        // a change is in flight -> LED blinks
  bool blink_state_{false};  // current blink phase
  uint32_t blink_next_at_{0};
  bool intent_on_{false};    // what the last press wanted (join vs unjoin)
};

}  // namespace esphome::midi
