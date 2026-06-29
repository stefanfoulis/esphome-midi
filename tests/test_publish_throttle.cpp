#include "publish_throttle.h"
#include <gtest/gtest.h>

namespace esphome::midi::testing {

TEST(PublishThrottle, LeadingEdgePublishesFirstValueImmediately) {
  PublishThrottle<float> t;
  t.set_interval(50);
  float out = -1;
  t.submit(10.0f);
  EXPECT_TRUE(t.tick(1000, out));
  EXPECT_FLOAT_EQ(out, 10.0f);
  EXPECT_FALSE(t.tick(1000, out));  // nothing pending after flush
}

TEST(PublishThrottle, HoldsWithinWindowThenEmitsRestingValue) {
  PublishThrottle<float> t;
  t.set_interval(50);
  float out = -1;
  t.submit(10.0f);
  ASSERT_TRUE(t.tick(1000, out));  // leading at t=1000

  t.submit(20.0f);
  EXPECT_FALSE(t.tick(1020, out));  // within window -> held
  t.submit(30.0f);                  // newer value supersedes the held one
  EXPECT_FALSE(t.tick(1049, out));  // still within window

  ASSERT_TRUE(t.tick(1050, out));   // window elapsed -> emit resting (latest)
  EXPECT_FLOAT_EQ(out, 30.0f);
  EXPECT_FALSE(t.tick(1100, out));  // nothing pending after flush
}

TEST(PublishThrottle, SteadyStreamEmitsAboutOncePerWindow) {
  PublishThrottle<float> t;
  t.set_interval(100);
  float out = -1;
  uint32_t now = 0;
  int publishes = 0;
  for (int i = 0; i < 100; i++) {  // a value every 10ms for ~1s
    t.submit(static_cast<float>(i));
    if (t.tick(now, out))
      publishes++;
    now += 10;
  }
  // leading + ~1 per 100ms window over ~1000ms.
  EXPECT_GE(publishes, 9);
  EXPECT_LE(publishes, 12);
}

TEST(PublishThrottle, DisabledPublishesEveryValue) {
  PublishThrottle<float> t;
  t.set_interval(0);
  float out = -1;
  t.submit(1.0f);
  EXPECT_TRUE(t.tick(0, out));
  EXPECT_FLOAT_EQ(out, 1.0f);
  t.submit(2.0f);
  EXPECT_TRUE(t.tick(0, out));
  EXPECT_FLOAT_EQ(out, 2.0f);
}

TEST(PublishThrottle, BoolRestingValuePreserved) {
  PublishThrottle<bool> t;
  t.set_interval(50);
  bool out = false;
  t.submit(true);
  ASSERT_TRUE(t.tick(1000, out));
  EXPECT_TRUE(out);
  t.submit(false);                  // release within window
  EXPECT_FALSE(t.tick(1010, out));  // held
  ASSERT_TRUE(t.tick(1050, out));   // resting state (false) published
  EXPECT_FALSE(out);
}

}  // namespace esphome::midi::testing
