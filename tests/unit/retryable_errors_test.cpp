// Retry classification for provider error text (errors.h) and the subagent
// catalog header (format_provider_catalog_for_prompt).

#include <qcode/config/provider_info.h>
#include <qcode/core/errors.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <cctype>
#include <string>
#include <vector>

namespace qcode {
namespace {

TEST(RetryableErrorsTest, ProviderStreamIdleTimeoutIsRetryable) {
  EXPECT_TRUE(is_error_message_retryable("Timeout waiting for next event"));
}

TEST(RetryableErrorsTest, ExtendedLockoutIsNotRetryable) {
  EXPECT_FALSE(is_error_message_retryable(
      "Rate limit / quota lockout: upstream requested Retry-After of 112751s"));
}

TEST(RetryableErrorsTest, PlainRateLimitStillRetryable) {
  EXPECT_TRUE(is_error_message_retryable("rate limit exceeded"));
}

// Antigravity daily quota: resets hours later, so retrying only burns time.
TEST(RetryableErrorsTest, IndividualQuotaReachedIsNotRetryable) {
  const std::string msg =
      "Antigravity API error (429): Individual quota reached. Please upgrade your subscription...";
  EXPECT_FALSE(is_error_message_retryable(msg));
  EXPECT_TRUE(is_quota_lockout_message(msg));
  EXPECT_FALSE(is_error_message_retryable("QUOTA REACHED for this project"));
}

TEST(RetryableErrorsTest, QuotaLockoutMarkersAreCaseInsensitive) {
  EXPECT_TRUE(is_quota_lockout_message("Rate limit / quota lockout: Retry-After of 9s"));
  EXPECT_TRUE(is_quota_lockout_message("Individual Quota reached"));
  EXPECT_FALSE(is_quota_lockout_message("rate limit exceeded"));
  EXPECT_FALSE(is_quota_lockout_message("Timeout waiting for next event"));
}

TEST(RetryableErrorsTest, RequestTimeoutStillRetryable) {
  EXPECT_TRUE(is_error_message_retryable("Request timeout"));
}

TEST(RetryableErrorsTest, EmptyAndUnrelatedMessagesNotRetryable) {
  EXPECT_FALSE(is_error_message_retryable(""));
  EXPECT_FALSE(is_error_message_retryable("invalid_request_error: bad field"));
}

std::string lower_copy(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return s;
}

TEST(SubagentCatalogHeaderTest, StatesNoFallbackAndResumePolicy) {
  ProviderInfo provider;
  provider.id = "anthropic";
  provider.name = "Anthropic";
  ModelInfo model;
  model.id = "claude-haiku-5-5";
  model.name = "Claude Haiku 5.5";
  model.tool_call = true;
  provider.models.push_back(model);

  const std::string out = format_provider_catalog_for_prompt({provider}, "anthropic", "claude-haiku-5-5");
  ASSERT_FALSE(out.empty());
  EXPECT_NE(out.find("### Models for subagents (from opencode.json)"), std::string::npos);
  const std::string lower = lower_copy(out);
  EXPECT_NE(lower.find("no automatic fallback"), std::string::npos);
  EXPECT_NE(lower.find("task_id"), std::string::npos);
}

}  // namespace
}  // namespace qcode
