#include "echo_probe.h"
#include <gtest/gtest.h>

namespace esphome::midi::testing {

static MidiMessage probe_cc(uint8_t value) {
  MidiMessage msg;
  msg.type = MidiMessageType::CONTROL_CHANGE;
  msg.channel = EchoProbe::PROBE_CHANNEL - 1;
  msg.data1 = EchoProbe::PROBE_CONTROLLER;
  msg.data2 = value;
  return msg;
}

// The first-ever poll() call only establishes the "first poll" reference
// point (INITIAL_DELAY_MS is relative to it) and never sends a probe itself
// — see FirstProbeDueAfterInitialDelay. Every other test needs a probe sent
// right away, so it primes at t=0 before advancing to INITIAL_DELAY_MS.
static void prime(EchoProbe &p) {
  uint8_t nonce;
  p.poll(0, nonce);
}

TEST(EchoProbe, FirstProbeDueAfterInitialDelay) {
  EchoProbe p;
  uint8_t nonce;
  EXPECT_FALSE(p.poll(0, nonce));
  EXPECT_FALSE(p.poll(EchoProbe::INITIAL_DELAY_MS - 1, nonce));
  ASSERT_TRUE(p.poll(EchoProbe::INITIAL_DELAY_MS, nonce));
  EXPECT_EQ(nonce, 1);
}

TEST(EchoProbe, MatchingEchoWithinWindowIsDetected) {
  EchoProbe p;
  uint8_t nonce;
  prime(p);
  ASSERT_TRUE(p.poll(EchoProbe::INITIAL_DELAY_MS, nonce));

  const uint32_t t = EchoProbe::INITIAL_DELAY_MS + EchoProbe::ECHO_WINDOW_MS - 1;
  EXPECT_TRUE(p.on_message(probe_cc(nonce), t));

  EXPECT_FALSE(p.detected());  // not resolved until the next poll()
  EXPECT_FALSE(p.poll(t, nonce));
  EXPECT_TRUE(p.has_result());
  EXPECT_TRUE(p.detected());
  EXPECT_TRUE(p.take_changed());
  EXPECT_FALSE(p.take_changed());  // consumed
}

TEST(EchoProbe, NoEchoResolvesCleanAfterWindow) {
  EchoProbe p;
  uint8_t nonce;
  prime(p);
  const uint32_t sent = EchoProbe::INITIAL_DELAY_MS;
  ASSERT_TRUE(p.poll(sent, nonce));

  EXPECT_FALSE(p.poll(sent + EchoProbe::ECHO_WINDOW_MS - 1, nonce));  // still waiting
  EXPECT_FALSE(p.detected());
  EXPECT_FALSE(p.has_result());

  EXPECT_FALSE(p.poll(sent + EchoProbe::ECHO_WINDOW_MS, nonce));  // window elapsed -> clean
  EXPECT_TRUE(p.has_result());
  EXPECT_FALSE(p.detected());
  EXPECT_TRUE(p.take_changed());  // first result is published, even when clean
  EXPECT_FALSE(p.take_changed());

  // A further clean probe is not a transition.
  ASSERT_TRUE(p.poll(sent + EchoProbe::ECHO_WINDOW_MS + EchoProbe::CLEAN_INTERVAL_MS, nonce));
  EXPECT_FALSE(p.poll(sent + 2 * EchoProbe::ECHO_WINDOW_MS + EchoProbe::CLEAN_INTERVAL_MS, nonce));
  EXPECT_FALSE(p.take_changed());
}

TEST(EchoProbe, LateEchoAfterWindowIsIgnored) {
  EchoProbe p;
  uint8_t nonce;
  prime(p);
  const uint32_t sent = EchoProbe::INITIAL_DELAY_MS;
  ASSERT_TRUE(p.poll(sent, nonce));

  const uint32_t late = sent + EchoProbe::ECHO_WINDOW_MS + 1;
  EXPECT_TRUE(p.on_message(probe_cc(nonce), late));  // consumed, but too late to match

  EXPECT_FALSE(p.poll(late, nonce));
  EXPECT_FALSE(p.detected());  // resolved clean, not echoed
}

TEST(EchoProbe, WrongNonceIgnoredButConsumed) {
  EchoProbe p;
  uint8_t nonce;
  prime(p);
  const uint32_t sent = EchoProbe::INITIAL_DELAY_MS;
  ASSERT_TRUE(p.poll(sent, nonce));

  EXPECT_TRUE(p.on_message(probe_cc(static_cast<uint8_t>(nonce + 1)), sent + 10));  // consumed

  EXPECT_FALSE(p.poll(sent + EchoProbe::ECHO_WINDOW_MS, nonce));
  EXPECT_FALSE(p.detected());  // mismatched value never counts as a match
}

TEST(EchoProbe, NonProbeControlChangeNotConsumed) {
  EchoProbe p;
  MidiMessage msg;
  msg.type = MidiMessageType::CONTROL_CHANGE;
  msg.channel = 0;  // channel 1, not the probe's channel 16
  msg.data1 = EchoProbe::PROBE_CONTROLLER;
  msg.data2 = 42;
  EXPECT_FALSE(p.on_message(msg, 0));

  msg.channel = EchoProbe::PROBE_CHANNEL - 1;
  msg.data1 = 7;  // not the probe controller
  EXPECT_FALSE(p.on_message(msg, 0));
}

TEST(EchoProbe, IntervalIsSixtySecondsWhileClean) {
  EchoProbe p;
  uint8_t nonce;
  prime(p);
  const uint32_t sent = EchoProbe::INITIAL_DELAY_MS;
  ASSERT_TRUE(p.poll(sent, nonce));
  const uint32_t resolved_at = sent + EchoProbe::ECHO_WINDOW_MS;
  EXPECT_FALSE(p.poll(resolved_at, nonce));  // resolves clean, schedules next

  EXPECT_FALSE(p.poll(resolved_at + EchoProbe::CLEAN_INTERVAL_MS - 1, nonce));
  EXPECT_TRUE(p.poll(resolved_at + EchoProbe::CLEAN_INTERVAL_MS, nonce));
}

TEST(EchoProbe, IntervalIsFiveSecondsWhileDetected) {
  EchoProbe p;
  uint8_t nonce;
  prime(p);
  uint32_t t = EchoProbe::INITIAL_DELAY_MS;
  ASSERT_TRUE(p.poll(t, nonce));
  ASSERT_TRUE(p.on_message(probe_cc(nonce), t));
  EXPECT_FALSE(p.poll(t, nonce));  // resolves echoed, schedules next at +5s
  ASSERT_TRUE(p.detected());

  EXPECT_FALSE(p.poll(t + EchoProbe::ECHO_INTERVAL_MS - 1, nonce));
  EXPECT_TRUE(p.poll(t + EchoProbe::ECHO_INTERVAL_MS, nonce));
}

TEST(EchoProbe, ClearingRequiresTwoConsecutiveCleanProbes) {
  EchoProbe p;
  uint8_t nonce;
  prime(p);
  uint32_t t = EchoProbe::INITIAL_DELAY_MS;

  // Probe 1: echoed -> detected.
  ASSERT_TRUE(p.poll(t, nonce));
  ASSERT_TRUE(p.on_message(probe_cc(nonce), t));
  EXPECT_FALSE(p.poll(t, nonce));
  ASSERT_TRUE(p.detected());
  ASSERT_TRUE(p.take_changed());
  t += EchoProbe::ECHO_INTERVAL_MS;  // detected -> next probe in 5s

  // Probe 2: clean (1st consecutive) -> still detected, no transition yet.
  ASSERT_TRUE(p.poll(t, nonce));
  t += EchoProbe::ECHO_WINDOW_MS;
  EXPECT_FALSE(p.poll(t, nonce));
  EXPECT_TRUE(p.detected());
  EXPECT_FALSE(p.take_changed());
  t += EchoProbe::ECHO_INTERVAL_MS;  // still detected (1 clean so far) -> still 5s cadence

  // Probe 3: clean (2nd consecutive) -> clears.
  ASSERT_TRUE(p.poll(t, nonce));
  t += EchoProbe::ECHO_WINDOW_MS;
  EXPECT_FALSE(p.poll(t, nonce));
  EXPECT_FALSE(p.detected());
  EXPECT_TRUE(p.take_changed());
}

TEST(EchoProbe, AnEchoBetweenCleansResetsTheStreak) {
  EchoProbe p;
  uint8_t nonce;
  prime(p);
  uint32_t t = EchoProbe::INITIAL_DELAY_MS;

  ASSERT_TRUE(p.poll(t, nonce));
  ASSERT_TRUE(p.on_message(probe_cc(nonce), t));
  EXPECT_FALSE(p.poll(t, nonce));
  ASSERT_TRUE(p.detected());
  ASSERT_TRUE(p.take_changed());  // consume the initial clean->detected transition
  t += EchoProbe::ECHO_INTERVAL_MS;  // detected -> next probe in 5s

  // One clean probe (1st consecutive).
  ASSERT_TRUE(p.poll(t, nonce));
  t += EchoProbe::ECHO_WINDOW_MS;
  EXPECT_FALSE(p.poll(t, nonce));
  EXPECT_TRUE(p.detected());
  t += EchoProbe::ECHO_INTERVAL_MS;  // still detected -> still 5s cadence

  // Echoed again -> streak resets, still detected (no spurious transition).
  ASSERT_TRUE(p.poll(t, nonce));
  ASSERT_TRUE(p.on_message(probe_cc(nonce), t));
  EXPECT_FALSE(p.poll(t, nonce));
  EXPECT_TRUE(p.detected());
  EXPECT_FALSE(p.take_changed());
  t += EchoProbe::ECHO_INTERVAL_MS;

  // Two clean probes are needed again from here, one is not enough.
  ASSERT_TRUE(p.poll(t, nonce));
  t += EchoProbe::ECHO_WINDOW_MS;
  EXPECT_FALSE(p.poll(t, nonce));
  EXPECT_TRUE(p.detected());
}

TEST(EchoProbe, NonceStartsAtOneAndWrapsAfter127) {
  EchoProbe p;
  uint8_t nonce;
  prime(p);
  uint32_t t = EchoProbe::INITIAL_DELAY_MS;
  ASSERT_TRUE(p.poll(t, nonce));
  EXPECT_EQ(nonce, 1);

  for (uint8_t expected = 2; expected <= 127; expected++) {
    t += EchoProbe::ECHO_WINDOW_MS;
    EXPECT_FALSE(p.poll(t, nonce));  // resolves clean, schedules next
    t += EchoProbe::CLEAN_INTERVAL_MS;
    ASSERT_TRUE(p.poll(t, nonce));
    EXPECT_EQ(nonce, expected);
    EXPECT_NE(nonce, 0);
  }

  // One more cycle wraps 127 -> 1.
  t += EchoProbe::ECHO_WINDOW_MS;
  EXPECT_FALSE(p.poll(t, nonce));
  t += EchoProbe::CLEAN_INTERVAL_MS;
  ASSERT_TRUE(p.poll(t, nonce));
  EXPECT_EQ(nonce, 1);
}

}  // namespace esphome::midi::testing
