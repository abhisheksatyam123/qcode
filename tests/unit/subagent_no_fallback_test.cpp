// A subagent runs only on the model the lead asked for. When that model fails,
// the error goes back to the lead as an error carrying the task_id (the lead
// may resume it with another model). No silent fallback, no "fallback" metadata,
// and a provider lockout is not retried in place.
#include <qcode/config/provider_info.h>
#include <qcode/generation/generation_service.h>
#include <qcode/session/session_store.h>
#include <qcode/tools/task_tool.h>

#include <gtest/gtest.h>

#include <atomic>
#include <memory>
#include <set>
#include <string>
#include <vector>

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

// ──────────────────────────────────────────────────────────────
//  Main-turn failover: select_fallback_candidate must never pick a model
//  that cannot run a tool loop (tool_call: false) or a retired Zen id.
// ──────────────────────────────────────────────────────────────

ModelInfo make_model(const std::string& id, bool tool_call) {
  ModelInfo model;
  model.id = id;
  model.name = id;
  model.tool_call = tool_call;
  model.input_cost = 1.0;   // priced, so the free-only rule does not apply
  model.output_cost = 1.0;
  return model;
}

ProviderInfo make_provider(const std::string& id, std::vector<ModelInfo> models) {
  ProviderInfo provider;
  provider.id = id;
  provider.name = id;
  provider.api_key = "test-key";  // authenticated
  provider.models = std::move(models);
  return provider;
}

TEST(SubagentNoFallbackTest, FailoverNeverPicksToolCallFalseModel) {
  // Only other authenticated model has tool_call = false: no fallback at all.
  const std::vector<ProviderInfo> providers = {
      make_provider("acme", {make_model("main", true)}),
      make_provider("beta", {make_model("no-tools", false)}),
  };
  EXPECT_FALSE(select_fallback_candidate(providers, "acme", "main").has_value());
}

TEST(SubagentNoFallbackTest, FailoverPicksToolCallTrueOverToolCallFalse) {
  const std::vector<ProviderInfo> providers = {
      make_provider("acme", {make_model("main", true)}),
      make_provider("beta", {make_model("no-tools", false), make_model("with-tools", true)}),
  };
  const auto target = select_fallback_candidate(providers, "acme", "main");
  ASSERT_TRUE(target.has_value());
  EXPECT_EQ(target->model_id, "with-tools");
  ASSERT_NE(target->model_info, nullptr);
  EXPECT_TRUE(target->model_info->tool_call);
}

TEST(SubagentNoFallbackTest, FailoverExcludesRetiredZenModelEvenWhenNoOtherCandidate) {
  // minimax-m2.5-free is a retired Zen id (see zen_id_is_retired in config.cpp).
  // It has tool_call = true and is free, so only is_model_working excludes it.
  const std::vector<ProviderInfo> providers = {
      make_provider("acme", {make_model("main", true)}),
      make_provider("opencode", {make_model("minimax-m2.5-free", true)}),
  };
  EXPECT_FALSE(select_fallback_candidate(providers, "acme", "main").has_value());
}

}  // namespace
}  // namespace qcode
