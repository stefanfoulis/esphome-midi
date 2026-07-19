#include "sync_engine.h"
#include <gtest/gtest.h>

namespace esphome::midi::testing {

using State = SyncEngine::State;
using Action = SyncEngine::Action;

// Helper: a default 0..127 <-> 0..255 engine like a MIDI fader <-> brightness.
static SyncEngine make_engine(uint32_t throttle = 0, uint32_t active_timeout = 300) {
  SyncEngine e;
  e.set_source_range(0, 127);
  e.set_target_range(0, 255);
  e.set_command_throttle(throttle);
  e.set_active_timeout(active_timeout);
  e.set_reconcile_threshold(1.0f);
  return e;
}

// ---- Scaling (Phase A) ------------------------------------------------------

TEST(SyncEngine, ScalesSourceToTargetEndpoints) {
  auto e = make_engine();
  EXPECT_FLOAT_EQ(e.to_target_(0), 0.0f);
  EXPECT_FLOAT_EQ(e.to_target_(127), 255.0f);
  EXPECT_NEAR(e.to_target_(64), 128.5f, 0.01f);  // 64/127*255
}

TEST(SyncEngine, ScalesTargetToSourceEndpoints) {
  auto e = make_engine();
  EXPECT_FLOAT_EQ(e.to_source_(0), 0.0f);
  EXPECT_FLOAT_EQ(e.to_source_(255), 127.0f);
  EXPECT_NEAR(e.to_source_(34), 16.94f, 0.01f);  // 34/255*127 (the live brightness)
}

TEST(SyncEngine, ScalingClampsOutOfRange) {
  auto e = make_engine();
  EXPECT_FLOAT_EQ(e.to_target_(-10), 0.0f);
  EXPECT_FLOAT_EQ(e.to_target_(200), 255.0f);
  EXPECT_FLOAT_EQ(e.to_source_(-5), 0.0f);
  EXPECT_FLOAT_EQ(e.to_source_(999), 127.0f);
}

TEST(SyncEngine, ScalingHonoursCustomRanges) {
  SyncEngine e;
  e.set_source_range(0, 100);
  e.set_target_range(0, 255);
  EXPECT_NEAR(e.to_target_(50), 127.5f, 0.01f);
  EXPECT_NEAR(e.to_source_(255), 100.0f, 0.01f);
}

TEST(SyncEngine, InvertedTargetRangeMapsWarmthKnob) {
  // Warmth knob: source up (clockwise) = warmer = kelvin DOWN.
  SyncEngine e;
  e.set_source_range(0, 127);
  e.set_target_range(6959, 2758);  // inverted: ceiling light kelvin range
  e.set_command_throttle(0);
  EXPECT_FLOAT_EQ(e.to_target_(0), 6959.0f);    // knob at 0 -> coolest
  EXPECT_FLOAT_EQ(e.to_target_(127), 2758.0f);  // knob at max -> warmest
  EXPECT_NEAR(e.to_target_(64), 4841.6f, 1.0f);
  // Reverse direction (follow): kelvin -> knob.
  EXPECT_FLOAT_EQ(e.to_source_(6959), 0.0f);
  EXPECT_FLOAT_EQ(e.to_source_(2758), 127.0f);
  // Clamping still works on the inverted axis.
  EXPECT_FLOAT_EQ(e.to_source_(7500), 0.0f);    // beyond cool end
  EXPECT_FLOAT_EQ(e.to_source_(2000), 127.0f);  // beyond warm end
}

TEST(SyncEngine, InvertedRangeRoundTripsThroughStateMachine) {
  SyncEngine e;
  e.set_source_range(0, 127);
  e.set_target_range(4000, 2202);  // office spot kelvin, inverted
  e.set_command_throttle(0);
  e.set_active_timeout(300);
  e.set_reconcile_threshold(1.0f);
  SyncEngine::Action a;
  // Device move to max warmth -> command the warm end.
  e.notify_device(127, 1000);
  ASSERT_TRUE(e.poll(1000, a));
  EXPECT_TRUE(a.command);
  EXPECT_FLOAT_EQ(a.command_target, 2202.0f);
  // Quiet -> IDLE; then an external change to coolest applies knob to 0.
  e.poll(1400, a);  // ACTIVE->IDLE transition
  e.notify_follow(4000);
  ASSERT_TRUE(e.poll(1500, a));
  EXPECT_TRUE(a.apply);
  EXPECT_FLOAT_EQ(a.apply_source, 0.0f);
}

// ---- Command direction: device -> entity (Phases A/B/C) ---------------------

TEST(SyncEngine, DeviceMoveEntersActiveAndEmitsCommandLeadingEdge) {
  auto e = make_engine(/*throttle=*/100);
  Action a;
  e.notify_device(127, 1000);
  EXPECT_EQ(e.state(), State::ACTIVE);
  ASSERT_TRUE(e.poll(1000, a));  // leading edge
  EXPECT_TRUE(a.command);
  EXPECT_FALSE(a.apply);
  EXPECT_FLOAT_EQ(a.command_target, 255.0f);
}

TEST(SyncEngine, CommandStreamThrottledLeadingPlusTrailing) {
  auto e = make_engine(/*throttle=*/100);
  Action a;
  int commands = 0;
  float last = -1;
  // A value every 10ms for ~1s (like a fast sweep 0..127).
  for (int i = 0; i <= 100; i++) {
    e.notify_device(static_cast<float>(i) * 127.0f / 100.0f, i * 10);
    if (e.poll(i * 10, a) && a.command) {
      commands++;
      last = a.command_target;
    }
  }
  // Leading + ~1/100ms over 1s.
  EXPECT_GE(commands, 9);
  EXPECT_LE(commands, 12);
  // After the sweep, drain the trailing/resting value (state goes IDLE first).
  for (int t = 1010; t <= 1500 && !(a.command); t += 10)
    e.poll(t, a);
  EXPECT_FLOAT_EQ(last, 255.0f);  // resting value (127->255) landed
}

// ---- Follow direction: entity -> surface (Phase C) -------------------------

TEST(SyncEngine, IdleFollowAppliesToSurface) {
  auto e = make_engine();
  Action a;
  e.notify_follow(34);  // external light change, brightness 34
  ASSERT_TRUE(e.poll(1000, a));
  EXPECT_TRUE(a.apply);
  EXPECT_FALSE(a.command);
  EXPECT_NEAR(a.apply_source, 16.94f, 0.01f);  // 34 -> ~17
}

TEST(SyncEngine, FollowGatedWhileActive) {
  auto e = make_engine(/*throttle=*/0, /*active_timeout=*/300);
  Action a;
  e.notify_device(100, 1000);  // hand on the surface
  ASSERT_TRUE(e.poll(1000, a));
  EXPECT_TRUE(a.command);

  // A light change arrives mid-move: must NOT be written to the surface.
  e.notify_follow(0);
  EXPECT_FALSE(e.poll(1100, a));  // still ACTIVE, gated, throttle empty
  EXPECT_EQ(e.state(), State::ACTIVE);
}

TEST(SyncEngine, ReconcilesToTruthAfterRelease) {
  auto e = make_engine(/*throttle=*/0, /*active_timeout=*/300);
  Action a;
  e.notify_device(100, 1000);
  ASSERT_TRUE(e.poll(1000, a));
  EXPECT_TRUE(a.command);

  // External change during the move (gated).
  e.notify_follow(255);  // -> source 127
  EXPECT_FALSE(e.poll(1100, a));

  // Quiet > active_timeout: reconcile to the entity's value.
  ASSERT_TRUE(e.poll(1400, a));
  EXPECT_EQ(e.state(), State::IDLE);
  EXPECT_TRUE(a.apply);
  EXPECT_FLOAT_EQ(a.apply_source, 127.0f);
}

TEST(SyncEngine, ReconcileSuppressedWhenAlreadyAligned) {
  auto e = make_engine(/*throttle=*/0, /*active_timeout=*/300);
  Action a;
  // Surface at 100; entity reports the matching brightness (100->~201).
  e.notify_device(100, 1000);
  ASSERT_TRUE(e.poll(1000, a));
  e.notify_follow(e.to_target_(100));  // exactly aligned
  EXPECT_FALSE(e.poll(1100, a));       // gated
  // Quiet -> IDLE, but no divergence -> no apply (no motor hunting).
  EXPECT_FALSE(e.poll(1400, a));
  EXPECT_EQ(e.state(), State::IDLE);
}

TEST(SyncEngine, SubThresholdIdleChangeIgnored) {
  auto e = make_engine();
  Action a;
  e.notify_follow(0);
  ASSERT_TRUE(e.poll(1000, a));  // first follow always applies (surface unknown)
  EXPECT_TRUE(a.apply);
  EXPECT_FLOAT_EQ(a.apply_source, 0.0f);
  // A change that maps within 1 source unit must not re-drive the surface.
  e.notify_follow(1);  // 1/255*127 = ~0.5 source units < threshold 1.0
  EXPECT_FALSE(e.poll(1100, a));
}

TEST(SyncEngine, FirstFollowAppliesEvenAtZero) {
  auto e = make_engine();
  Action a;
  e.notify_follow(0);  // light off at boot; surface position unknown (NaN)
  ASSERT_TRUE(e.poll(1000, a));
  EXPECT_TRUE(a.apply);
  EXPECT_FLOAT_EQ(a.apply_source, 0.0f);
}

TEST(SyncEngine, CommandAndApplyCanCoexistInOnePoll) {
  // After release, a pending trailing command and a pending reconcile may both
  // be due on the transition poll.
  auto e = make_engine(/*throttle=*/100, /*active_timeout=*/300);
  Action a;
  e.notify_device(50, 1000);
  ASSERT_TRUE(e.poll(1000, a));  // leading command
  EXPECT_TRUE(a.command);
  e.notify_device(60, 1050);     // held in throttle window
  e.notify_follow(255);          // gated while ACTIVE
  // t=1400: ACTIVE->IDLE, throttle window (>100ms since last emit) flushes the
  // trailing command, and reconcile applies the follow.
  ASSERT_TRUE(e.poll(1400, a));
  EXPECT_TRUE(a.command);
  EXPECT_NEAR(a.command_target, e.to_target_(60), 0.01f);
  EXPECT_TRUE(a.apply);
  EXPECT_FLOAT_EQ(a.apply_source, 127.0f);
}

}  // namespace esphome::midi::testing
