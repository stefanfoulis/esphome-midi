#include "sync_engine.h"
#include <gtest/gtest.h>

namespace esphome::midi::testing {

using State = SyncEngine::State;
using Action = SyncEngine::Action;

// Helper: a default 0..127 <-> 0..255 engine like a MIDI fader <-> brightness.
// settle_timeout is disabled here; the echo-settle tests configure it explicitly.
static SyncEngine make_engine(uint32_t throttle = 0, uint32_t active_timeout = 300) {
  SyncEngine e;
  e.set_source_range(0, 127);
  e.set_target_range(0, 255);
  e.set_command_throttle(throttle);
  e.set_active_timeout(active_timeout);
  e.set_reconcile_threshold(1.0f);
  e.set_settle_timeout(0);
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
  e.set_settle_timeout(0);
  SyncEngine::Action a;
  // Device move to max warmth -> command the warm end.
  e.notify_device(127, 1000);
  ASSERT_TRUE(e.poll(1000, a));
  EXPECT_TRUE(a.command);
  EXPECT_FLOAT_EQ(a.command_target, 2202.0f);
  // Quiet -> IDLE; then an external change to coolest applies knob to 0.
  e.poll(1400, a);  // ACTIVE->IDLE transition
  e.notify_follow(4000, 1450);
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
  e.notify_follow(34, 900);  // external light change, brightness 34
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
  e.notify_follow(0, 1050);
  EXPECT_FALSE(e.poll(1100, a));  // still ACTIVE, gated, throttle empty
  EXPECT_EQ(e.state(), State::ACTIVE);
}

TEST(SyncEngine, ReconcilesToTruthAfterRelease) {
  auto e = make_engine(/*throttle=*/0, /*active_timeout=*/300);
  Action a;
  e.notify_device(100, 1000);
  ASSERT_TRUE(e.poll(1000, a));
  EXPECT_TRUE(a.command);

  // External change during the move (received after our command -> fresh).
  e.notify_follow(255, 1100);  // -> source 127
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
  // Surface at 100; entity echoes the matching value back.
  e.notify_device(100, 1000);
  ASSERT_TRUE(e.poll(1000, a));
  e.notify_follow(e.to_target_(100), 1100);  // exactly aligned (our echo)
  EXPECT_FALSE(e.poll(1100, a));             // gated
  // Quiet -> IDLE, but no divergence -> no apply (no motor hunting).
  EXPECT_FALSE(e.poll(1400, a));
  EXPECT_EQ(e.state(), State::IDLE);
}

TEST(SyncEngine, SubThresholdIdleChangeIgnored) {
  auto e = make_engine();
  Action a;
  e.notify_follow(0, 900);
  ASSERT_TRUE(e.poll(1000, a));  // first follow always applies (surface unknown)
  EXPECT_TRUE(a.apply);
  EXPECT_FLOAT_EQ(a.apply_source, 0.0f);
  // A change that maps within 1 source unit must not re-drive the surface.
  e.notify_follow(1, 1050);  // 1/255*127 = ~0.5 source units < threshold 1.0
  EXPECT_FALSE(e.poll(1100, a));
}

TEST(SyncEngine, FirstFollowAppliesEvenAtZero) {
  auto e = make_engine();
  Action a;
  e.notify_follow(0, 900);  // light off at boot; surface position unknown (NaN)
  ASSERT_TRUE(e.poll(1000, a));
  EXPECT_TRUE(a.apply);
  EXPECT_FLOAT_EQ(a.apply_source, 0.0f);
}

TEST(SyncEngine, TrailingCommandWinsOverMidMoveExternalChange) {
  // An external change arriving DURING our move is superseded by our trailing
  // command (last-writer-wins): the surface must NOT be yanked to the external
  // value; the entity will echo our final command instead.
  auto e = make_engine(/*throttle=*/100, /*active_timeout=*/300);
  Action a;
  e.notify_device(50, 1000);
  ASSERT_TRUE(e.poll(1000, a));  // leading command
  EXPECT_TRUE(a.command);
  e.notify_device(60, 1050);      // held in throttle window
  e.notify_follow(255, 1060);     // external change mid-move
  // t=1400: ACTIVE->IDLE + trailing command flushes. The held follow (1060)
  // now predates the trailing command (1400) -> stale -> NO apply.
  ASSERT_TRUE(e.poll(1400, a));
  EXPECT_TRUE(a.command);
  EXPECT_NEAR(a.command_target, e.to_target_(60), 0.01f);
  EXPECT_FALSE(a.apply);
  // The entity echoes our final command -> aligned -> still no motor move.
  e.notify_follow(e.to_target_(60), 1900);
  EXPECT_FALSE(e.poll(1900, a));
}

// ---- Echo-settle + causal gates (stale-follow "fight back" regressions) -----

TEST(SyncEngine, PreSweepFollowNeverYanksBack) {
  // THE reported bug: quick sweep, MA echoes lag by >settle. The only held
  // follow at reconcile time is the PRE-sweep volume -> old code snapped the
  // fader back to its original position, then forward again on the late echo.
  // The freshness gate must defer instead: a follow received BEFORE our last
  // command is superseded truth.
  auto e = make_engine(/*throttle=*/0, /*active_timeout=*/300);
  Action a;
  e.notify_follow(e.to_target_(30), 500);  // original volume
  ASSERT_TRUE(e.poll(600, a));             // initial follow applies (surface -> 30)
  EXPECT_FLOAT_EQ(a.apply_source, 30.0f);

  e.notify_device(100, 1000);  // quick wipe to 100
  ASSERT_TRUE(e.poll(1000, a));
  EXPECT_TRUE(a.command);

  // Release; NO fresh echo yet. Reconcile must NOT yank back to 30 — not at
  // the transition, not seconds later.
  EXPECT_FALSE(e.poll(1400, a));
  EXPECT_FALSE(e.poll(3000, a));

  // The late echo of our own command finally arrives: matches -> no move.
  e.notify_follow(e.to_target_(100), 3100);
  EXPECT_FALSE(e.poll(3200, a));
}

TEST(SyncEngine, IntermediateEchoOfOwnSweepIgnored) {
  // Late echoes of our own INTERMEDIATE commands (fresh by timestamp, stale by
  // value) must be recognized via the recent-command ring and never applied.
  auto e = make_engine(/*throttle=*/0, /*active_timeout=*/300);
  Action a;
  e.notify_device(60, 1000);
  ASSERT_TRUE(e.poll(1000, a));  // command 60
  e.notify_device(100, 1100);
  ASSERT_TRUE(e.poll(1100, a));  // command 100
  EXPECT_FALSE(e.poll(1500, a));  // IDLE, nothing pending

  e.notify_follow(e.to_target_(60), 1600);  // echo of the intermediate
  EXPECT_FALSE(e.poll(1600, a));            // ring match -> ignored
  e.notify_follow(e.to_target_(100), 1700);  // echo of the final
  EXPECT_FALSE(e.poll(1700, a));             // aligned/ring match -> ignored
  // A genuinely external value (never commanded) still applies.
  e.notify_follow(e.to_target_(20), 2000);
  ASSERT_TRUE(e.poll(2000, a));
  EXPECT_TRUE(a.apply);
  EXPECT_NEAR(a.apply_source, 20.0f, 0.01f);
}

TEST(SyncEngine, StaleFollowAfterSweepDoesNotYankSurfaceBack) {
  // Settle window: echoes lagging < settle are absorbed before reconcile runs.
  auto e = make_engine(/*throttle=*/0, /*active_timeout=*/300);
  e.set_settle_timeout(500);
  Action a;

  e.notify_device(100, 1000);  // sweep ends at 100
  ASSERT_TRUE(e.poll(1000, a));  // command emitted at t=1000
  EXPECT_TRUE(a.command);

  e.notify_follow(e.to_target_(50), 1200);  // laggy echo (already fresh)
  // t=1400: ACTIVE->IDLE, but settle window (1000+500) not elapsed -> NO apply.
  EXPECT_FALSE(e.poll(1400, a));
  // Fresh echo of the final command lands before the gate opens.
  e.notify_follow(e.to_target_(100), 1450);
  // t=1600: settled; follow matches our command (ring) -> still no motor move.
  EXPECT_FALSE(e.poll(1600, a));
}

TEST(SyncEngine, SettledDivergentFollowStillReconciles) {
  // The gates defer echoes; they must not swallow a genuine divergence.
  auto e = make_engine(/*throttle=*/0, /*active_timeout=*/300);
  e.set_settle_timeout(500);
  Action a;
  e.notify_device(100, 1000);
  ASSERT_TRUE(e.poll(1000, a));
  e.notify_follow(e.to_target_(20), 1100);  // entity really is elsewhere
  EXPECT_FALSE(e.poll(1400, a));            // deferred (settling)
  ASSERT_TRUE(e.poll(1600, a));             // gate open -> one corrective move
  EXPECT_TRUE(a.apply);
  EXPECT_NEAR(a.apply_source, 20.0f, 0.01f);
}

TEST(SyncEngine, NeverCommandedFollowsImmediatelyDespiteSettle) {
  // A pure follower (boot, external-only changes) must not be delayed.
  auto e = make_engine();
  e.set_settle_timeout(500);
  Action a;
  e.notify_follow(128, 5);
  ASSERT_TRUE(e.poll(10, a));  // immediately, no settle wait
  EXPECT_TRUE(a.apply);
}

}  // namespace esphome::midi::testing
