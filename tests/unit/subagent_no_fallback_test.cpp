// A subagent runs only on the model the lead asked for. When that model fails,
// the error goes back to the lead as an error carrying the task_id (the lead
// may resume it with another model). No silent fallback, no "fallback" metadata,
// and a provider lockout is not retried in place.
#include <qcode/session/session_store.h>
#include <qcode/tools/task_tool.h>

#include <gtest/gtest.h>

#include <atomic>
#include <memory>
#include <string>

namespace qcode {
namespace {

TEST(SubagentNoFallbackTest, RunnerErrorReachesTheLeadWithTaskIdAndNoFallback) {
  const std::string lead = "no_fallback_lead";
  session::ensure_session_row(lead, "Lead", "p", "m", "/ws");

  int calls = 0;
  std::string model_seen;
  ToolExecutionContext context;
  context.session_id = lead;
  context.subagent_runner = [&calls, &model_seen](const JsonValue& args,
                                                  std::shared_ptr<std::atomic<bool>>) {
    ++calls;
    model_seen = args.value("model", "");
    return JsonValue{{"error", "opencode-go:deepseek-v4.1-flash: Model not found"}};
  };

  const JsonValue reply = TaskTool::execute(
      JsonValue{{"prompt", "do the thing"},
                {"description", "no fallback"},
                {"model", "opencode-go:deepseek-v4.1-flash"}},
      context);

  // Exactly one run, on exactly the requested model: no retry elsewhere.
  EXPECT_EQ(calls, 1);
  EXPECT_EQ(model_seen, "opencode-go:deepseek-v4.1-flash");

  ASSERT_TRUE(reply.contains("error"));
  const std::string error = reply["error"].get<std::string>();
  EXPECT_NE(error.find("Model not found"), std::string::npos);
  ASSERT_TRUE(reply.contains("metadata"));
  const JsonValue& metadata = reply["metadata"];
  EXPECT_EQ(metadata.value("status", ""), "error");
  EXPECT_NE(error.find("[task_id: " + metadata.value("task_id", std::string()) + "]"),
            std::string::npos);
  EXPECT_FALSE(metadata.contains("fallback"));
}

TEST(SubagentNoFallbackTest, LockoutIsNotRetried) {
  const std::string lead = "lockout_lead";
  session::ensure_session_row(lead, "Lead", "p", "m", "/ws");

  int calls = 0;
  ToolExecutionContext context;
  context.session_id = lead;
  context.subagent_runner = [&calls](const JsonValue&, std::shared_ptr<std::atomic<bool>>) {
    ++calls;
    return JsonValue{{"error", "Rate limit / quota lockout: upstream requested Retry-After of 112751s"}};
  };

  const JsonValue reply = TaskTool::execute(
      JsonValue{{"prompt", "do the thing"}, {"description", "lockout"}}, context);

  EXPECT_EQ(calls, 1);
  EXPECT_TRUE(reply.contains("error"));
}

// Hydrogen/Antigravity "Individual quota reached" (429) is a lockout too: it
// must not be retried in place, even though the text contains "429".
TEST(SubagentNoFallbackTest, IndividualQuotaIsNotRetried) {
  const std::string lead = "quota_lead";
  session::ensure_session_row(lead, "Lead", "p", "m", "/ws");

  int calls = 0;
  ToolExecutionContext context;
  context.session_id = lead;
  context.subagent_runner = [&calls](const JsonValue&, std::shared_ptr<std::atomic<bool>>) {
    ++calls;
    return JsonValue{{"error",
                      "Antigravity API error (429): Individual quota reached. Please upgrade your subscription..."}};
  };

  const JsonValue reply = TaskTool::execute(
      JsonValue{{"prompt", "do the thing"}, {"description", "quota"}}, context);

  EXPECT_EQ(calls, 1);
  EXPECT_TRUE(reply.contains("error"));
}

TEST(SubagentNoFallbackTest, TimeoutIsRetriedInPlace) {
  const std::string lead = "timeout_lead";
  session::ensure_session_row(lead, "Lead", "p", "m", "/ws");

  int calls = 0;
  ToolExecutionContext context;
  context.session_id = lead;
  context.subagent_runner = [&calls](const JsonValue&, std::shared_ptr<std::atomic<bool>>) {
    ++calls;
    return JsonValue{{"error", "Timeout waiting for next event"}};
  };

  const JsonValue reply = TaskTool::execute(
      JsonValue{{"prompt", "do the thing"}, {"description", "timeout"}}, context);

  EXPECT_EQ(calls, 3);  // 1 attempt + kMaxTransientRetries (2)
  EXPECT_TRUE(reply.contains("error"));
}

}  // namespace
}  // namespace qcode
