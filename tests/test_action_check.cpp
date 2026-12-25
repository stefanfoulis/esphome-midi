#include "action_check.h"
#include <gtest/gtest.h>

namespace esphome::midi::testing {

// Every want_check()/on_sent() flow needs the connection settled first (see
// CONNECT_SETTLE_MS): this observes a connect at t=0 and returns the first
// moment a check may be sent.
static uint32_t connect_and_settle(ActionCheck &c) {
  c.poll(0, true);
  return ActionCheck::CONNECT_SETTLE_MS;
}

TEST(ActionCheck, FirstCheckWantedOnlyWhenConnected) {
  ActionCheck c;
  const uint32_t t = connect_and_settle(c);
  EXPECT_FALSE(c.want_check(t, false));
  EXPECT_TRUE(c.want_check(t, true));
}

TEST(ActionCheck, NoCheckDuringSettleWindow) {
  ActionCheck c;
  c.poll(0, true);
  EXPECT_FALSE(c.want_check(ActionCheck::CONNECT_SETTLE_MS - 1, true));
  EXPECT_TRUE(c.want_check(ActionCheck::CONNECT_SETTLE_MS, true));
}

TEST(ActionCheck, ResponseResolvesAllowed) {
  ActionCheck c;
  const uint32_t t = connect_and_settle(c);
  ASSERT_TRUE(c.want_check(t, true));
  c.on_sent(42, t);
  EXPECT_FALSE(c.has_result());  // no verdict until the response arrives

  c.on_response(42, true);
  EXPECT_TRUE(c.has_result());
  EXPECT_FALSE(c.blocked());
  EXPECT_TRUE(c.take_changed());
}

TEST(ActionCheck, FailedActionStillResolvesAllowed) {
  // success=false means HA executed the call and the call itself failed
  // (e.g. unknown entity_id) — a response at all proves actions are allowed.
  ActionCheck c;
  const uint32_t t = connect_and_settle(c);
  c.on_sent(1, t);
  c.on_response(1, false);
  EXPECT_TRUE(c.has_result());
  EXPECT_FALSE(c.blocked());
}

TEST(ActionCheck, NotSentGivesNoVerdictAndKeepsCheckWanted) {
  // "Not sent" (no client took the request at all) teaches nothing — not
  // even a non-response — so it must not resolve a verdict, and the check
  // must be available again right away rather than waiting for a reconnect
  // or the hourly re-check. ha_actions.h routes two other cases through this
  // same call — a 2026.12+ "Not sent" auto-fail and a "Disconnected"
  // auto-fail, both synthesized by ESPHome's own API layer rather than
  // HA — so this also covers those.
  ActionCheck c;
  const uint32_t t = connect_and_settle(c);
  ASSERT_TRUE(c.want_check(t, true));
  c.on_sent(1, t);

  c.on_not_sent(1);
  EXPECT_FALSE(c.has_result());
  EXPECT_FALSE(c.take_changed());
  EXPECT_TRUE(c.want_check(t, true));
}

TEST(ActionCheck, NotSentForDifferentIdIsIgnored) {
  ActionCheck c;
  const uint32_t t = connect_and_settle(c);
  c.on_sent(1, t);
  c.on_not_sent(2);
  EXPECT_FALSE(c.want_check(t, true));  // check 1 is still outstanding
}

TEST(ActionCheck, SingleTimeoutGivesNoVerdictAndRetriesAfter30s) {
  // One dropped send looks identical to silence (see the class comment), so
  // a lone timeout must not resolve BLOCKED — it only schedules a quick
  // re-check rather than waiting the full hourly cadence.
  ActionCheck c;
  const uint32_t t = connect_and_settle(c);
  c.on_sent(1, t);
  c.poll(t + ActionCheck::RESPONSE_TIMEOUT_MS, true);
  EXPECT_FALSE(c.has_result());
  EXPECT_FALSE(c.take_changed());

  EXPECT_FALSE(c.want_check(t + ActionCheck::RETRY_AFTER_TIMEOUT_MS - 1, true));
  EXPECT_TRUE(c.want_check(t + ActionCheck::RETRY_AFTER_TIMEOUT_MS, true));
}

TEST(ActionCheck, TwoConsecutiveTimeoutsResolveBlocked) {
  ActionCheck c;
  const uint32_t t = connect_and_settle(c);
  c.on_sent(1, t);
  c.poll(t + ActionCheck::RESPONSE_TIMEOUT_MS, true);  // 1st timeout -> no verdict
  ASSERT_FALSE(c.has_result());

  const uint32_t t2 = t + ActionCheck::RETRY_AFTER_TIMEOUT_MS;
  ASSERT_TRUE(c.want_check(t2, true));
  c.on_sent(2, t2);
  c.poll(t2 + ActionCheck::RESPONSE_TIMEOUT_MS, true);  // 2nd timeout, nothing in between -> BLOCKED

  EXPECT_TRUE(c.has_result());
  EXPECT_TRUE(c.blocked());
  EXPECT_TRUE(c.take_changed());
}

TEST(ActionCheck, TimeoutThenResponseResolvesAllowed) {
  // A genuine reply after an inconclusive timeout resets the streak: it is
  // HA answering, which can only mean actions are allowed.
  ActionCheck c;
  const uint32_t t = connect_and_settle(c);
  c.on_sent(1, t);
  c.poll(t + ActionCheck::RESPONSE_TIMEOUT_MS, true);  // 1st timeout -> no verdict
  ASSERT_FALSE(c.has_result());

  const uint32_t t2 = t + ActionCheck::RETRY_AFTER_TIMEOUT_MS;
  ASSERT_TRUE(c.want_check(t2, true));
  c.on_sent(2, t2);
  c.on_response(2, true);

  EXPECT_TRUE(c.has_result());
  EXPECT_FALSE(c.blocked());
  EXPECT_TRUE(c.take_changed());
}

TEST(ActionCheck, TimeoutStreakResetsAcrossReconnect) {
  // A disconnect between two timeouts is a fresh start: the streak must not
  // carry over, so a single timeout right after reconnecting is still just
  // the first, not the confirming second.
  ActionCheck c;
  const uint32_t t = connect_and_settle(c);
  c.on_sent(1, t);
  c.poll(t + ActionCheck::RESPONSE_TIMEOUT_MS, true);  // 1st timeout -> streak 1
  ASSERT_FALSE(c.has_result());

  c.poll(t + ActionCheck::RESPONSE_TIMEOUT_MS + 1000, false);  // disconnect
  const uint32_t reconnected = t + ActionCheck::RESPONSE_TIMEOUT_MS + 2000;
  c.poll(reconnected, true);  // reconnect
  const uint32_t settled = reconnected + ActionCheck::CONNECT_SETTLE_MS;
  ASSERT_TRUE(c.want_check(settled, true));
  c.on_sent(2, settled);
  c.poll(settled + ActionCheck::RESPONSE_TIMEOUT_MS, true);  // one timeout post-reconnect

  EXPECT_FALSE(c.has_result());  // still just one of two needed
}

TEST(ActionCheck, TimeoutNotDeclaredIfDisconnectedMeanwhile) {
  // The response to an outstanding check can never arrive once disconnected,
  // so its silence must not be read as a BLOCKED verdict.
  ActionCheck c;
  const uint32_t t = connect_and_settle(c);
  c.on_sent(1, t);
  c.poll(t + 100, false);  // disconnects before the response window elapses
  c.poll(t + ActionCheck::RESPONSE_TIMEOUT_MS + 100, false);  // still disconnected
  EXPECT_FALSE(c.has_result());

  // Reconnecting past where the timeout would have landed still yields no
  // stale verdict — only a fresh, settled check (below) can produce one.
  c.poll(t + ActionCheck::RESPONSE_TIMEOUT_MS + 200, true);
  EXPECT_FALSE(c.has_result());
  EXPECT_FALSE(c.want_check(t + ActionCheck::RESPONSE_TIMEOUT_MS + 200, true));  // still settling
  EXPECT_TRUE(
      c.want_check(t + ActionCheck::RESPONSE_TIMEOUT_MS + 200 + ActionCheck::CONNECT_SETTLE_MS, true));
}

TEST(ActionCheck, NoSecondCheckWhileOneOutstanding) {
  ActionCheck c;
  const uint32_t t = connect_and_settle(c);
  c.on_sent(1, t);
  EXPECT_FALSE(c.want_check(t, true));
}

TEST(ActionCheck, ReconnectTriggersNewCheckAfterItSettles) {
  ActionCheck c;
  const uint32_t t = connect_and_settle(c);
  c.on_sent(1, t);
  c.on_response(1, true);  // resolves allowed; no periodic re-check from here
  EXPECT_FALSE(c.want_check(t + 1000, true));

  c.poll(t + 2000, false);
  c.poll(t + 3000, true);  // reconnect — restarts the settle window
  EXPECT_FALSE(c.want_check(t + 3000, true));
  EXPECT_FALSE(c.want_check(t + 3000 + ActionCheck::CONNECT_SETTLE_MS - 1, true));
  EXPECT_TRUE(c.want_check(t + 3000 + ActionCheck::CONNECT_SETTLE_MS, true));
}

TEST(ActionCheck, NoRecheckWhileAllowedOverHours) {
  ActionCheck c;
  const uint32_t t = connect_and_settle(c);
  c.on_sent(1, t);
  c.on_response(1, true);
  EXPECT_FALSE(c.want_check(t + 5 * ActionCheck::BLOCKED_RECHECK_MS, true));
}

TEST(ActionCheck, RecheckAfterOneHourWhileBlocked) {
  ActionCheck c;
  const uint32_t t = connect_and_settle(c);
  c.on_sent(1, t);
  c.poll(t + ActionCheck::RESPONSE_TIMEOUT_MS, true);  // 1st timeout
  const uint32_t t2 = t + ActionCheck::RETRY_AFTER_TIMEOUT_MS;
  c.on_sent(2, t2);
  c.poll(t2 + ActionCheck::RESPONSE_TIMEOUT_MS, true);  // 2nd timeout -> BLOCKED
  ASSERT_TRUE(c.blocked());

  EXPECT_FALSE(c.want_check(t2 + ActionCheck::BLOCKED_RECHECK_MS - 1, true));
  EXPECT_TRUE(c.want_check(t2 + ActionCheck::BLOCKED_RECHECK_MS, true));
}

TEST(ActionCheck, ResponseForDifferentIdIsIgnored) {
  ActionCheck c;
  const uint32_t t = connect_and_settle(c);
  c.on_sent(1, t);
  c.on_response(2, true);
  EXPECT_FALSE(c.has_result());
  EXPECT_FALSE(c.want_check(t, true));  // check 1 is still outstanding

  c.on_response(1, true);
  EXPECT_TRUE(c.has_result());
}

TEST(ActionCheck, TakeChangedSemantics) {
  ActionCheck c;
  const uint32_t t = connect_and_settle(c);
  c.on_sent(1, t);
  EXPECT_FALSE(c.take_changed());  // nothing resolved yet

  c.on_response(1, true);  // first-ever result -> counts as a change
  EXPECT_TRUE(c.take_changed());
  EXPECT_FALSE(c.take_changed());  // consumed

  // A later check that resolves to the same verdict is not a transition.
  c.on_sent(2, t + 1000);
  c.on_response(2, true);
  EXPECT_FALSE(c.take_changed());

  // Flipping the verdict (two consecutive timeouts instead of a response) is.
  c.on_sent(3, t + 2000);
  c.poll(t + 2000 + ActionCheck::RESPONSE_TIMEOUT_MS, true);  // 1st timeout -> no change yet
  EXPECT_FALSE(c.take_changed());
  const uint32_t retry = t + 2000 + ActionCheck::RETRY_AFTER_TIMEOUT_MS;
  c.on_sent(4, retry);
  c.poll(retry + ActionCheck::RESPONSE_TIMEOUT_MS, true);  // 2nd timeout -> BLOCKED
  EXPECT_TRUE(c.blocked());
  EXPECT_TRUE(c.take_changed());
}

}  // namespace esphome::midi::testing
