// The socket read timeout for a stream must stay below the consumer's idle
// limit, so a dead connection is retried while the consumer still waits.
#include <gtest/gtest.h>

#include <chrono>

#include <qcode/providers/stream_timeout.h>

namespace {

using std::chrono::seconds;
using qcode::providers::stream_read_timeout_for_idle_limit;

TEST(StreamReadTimeoutTest, CapsAtReadCapWhenIdleLimitIsLarge) {
  EXPECT_EQ(stream_read_timeout_for_idle_limit(seconds(150)), seconds(120));
  EXPECT_EQ(stream_read_timeout_for_idle_limit(seconds(300)), seconds(120));
}

TEST(StreamReadTimeoutTest, LeavesMarginBelowDefaultIdleLimit) {
  // Default per-event idle limit is 120 s: the read timeout must be below it.
  EXPECT_EQ(stream_read_timeout_for_idle_limit(seconds(120)), seconds(105));
  EXPECT_LT(stream_read_timeout_for_idle_limit(seconds(120)), seconds(120));
}

TEST(StreamReadTimeoutTest, FloorAtThirtySeconds) {
  EXPECT_EQ(stream_read_timeout_for_idle_limit(seconds(45)), seconds(30));
  EXPECT_EQ(stream_read_timeout_for_idle_limit(seconds(30)), seconds(30));
  EXPECT_EQ(stream_read_timeout_for_idle_limit(seconds(1)), seconds(30));
}

TEST(StreamReadTimeoutTest, ExplicitCapIsRespected) {
  EXPECT_EQ(stream_read_timeout_for_idle_limit(seconds(200), seconds(60)),
            seconds(60));
  EXPECT_EQ(stream_read_timeout_for_idle_limit(seconds(80), seconds(60)),
            seconds(60));
  EXPECT_EQ(stream_read_timeout_for_idle_limit(seconds(70), seconds(60)),
            seconds(55));
}

}  // namespace
