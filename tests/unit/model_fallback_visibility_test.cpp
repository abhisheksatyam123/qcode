// A silent subagent model fallback used to be visible only in the log and in
// metadata. run_subagent_turn now banners the output with
// "[model fallback: requested ... failed (...); ran on ...]" and returns a
// `fallback` object; finish_task must carry that object into the task result
// metadata the lead sees.
#include <qcode/session/session_store.h>
#include <qcode/tools/task_tool.h>

#include <gtest/gtest.h>

#include <atomic>
#include <memory>
#include <string>

namespace qcode {
namespace {

constexpr const char* kBanner =
    "[model fallback: requested antigravity:gemini-4-hydrogen failed "
    "(Antigravity token failed.); ran on anthropic:claude-opus-5-5]";

TEST(ModelFallbackVisibilityTest, FallbackBannerAndMetadataReachTheLead) {
  const std::string lead = "fallback_lead";
  session::ensure_session_row(lead, "Lead", "p", "m", "/ws");

  std::string requested_seen;
  ToolExecutionContext context;
  context.session_id = lead;
  context.subagent_runner = [&requested_seen](const JsonValue& args,
                                              std::shared_ptr<std::atomic<bool>>) {
    requested_seen = args.value("model", "");
    return JsonValue{
        {"output", std::string(kBanner) + "\n\nsubagent report"},
        {"provider", "anthropic"},
        {"model", "claude-opus-5-5"},
        {"fallback",
         {{"requested", "antigravity:gemini-4-hydrogen"},
          {"error", "Antigravity token failed."},
          {"used", "anthropic:claude-opus-5-5"}}}};
  };

  const JsonValue result = TaskTool::execute(
      JsonValue{{"prompt", "do the thing"},
                {"description", "fallback"},
                {"model", "antigravity:gemini-4-hydrogen"}},
      context);

  EXPECT_EQ(requested_seen, "antigravity:gemini-4-hydrogen");
  ASSERT_TRUE(result.contains("output"));
  const std::string output = result["output"].get<std::string>();
  EXPECT_EQ(output.rfind(kBanner, 0), 0u);
  EXPECT_NE(output.find("subagent report"), std::string::npos);

  ASSERT_TRUE(result.contains("metadata"));
  const JsonValue& metadata = result["metadata"];
  EXPECT_EQ(metadata.value("status", ""), "done");
  EXPECT_EQ(metadata.value("model", ""), "anthropic:claude-opus-5-5");
  ASSERT_TRUE(metadata.contains("fallback"));
  EXPECT_EQ(metadata["fallback"].value("requested", ""),
            "antigravity:gemini-4-hydrogen");
  EXPECT_EQ(metadata["fallback"].value("error", ""), "Antigravity token failed.");
  EXPECT_EQ(metadata["fallback"].value("used", ""), "anthropic:claude-opus-5-5");
}

TEST(ModelFallbackVisibilityTest, NoFallbackMeansNoFallbackMetadata) {
  const std::string lead = "no_fallback_lead";
  session::ensure_session_row(lead, "Lead", "p", "m", "/ws");

  ToolExecutionContext context;
  context.session_id = lead;
  context.subagent_runner = [](const JsonValue&,
                               std::shared_ptr<std::atomic<bool>>) {
    return JsonValue{{"output", "plain report"},
                     {"provider", "anthropic"},
                     {"model", "claude-opus-5-5"}};
  };

  const JsonValue result = TaskTool::execute(
      JsonValue{{"prompt", "do the thing"}, {"description", "plain"}}, context);
  ASSERT_TRUE(result.contains("metadata"));
  EXPECT_FALSE(result["metadata"].contains("fallback"));
}

}  // namespace
}  // namespace qcode
