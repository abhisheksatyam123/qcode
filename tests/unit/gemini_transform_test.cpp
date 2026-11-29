#include <qcode/transform/gemini_transform.h>

#include "providers/antigravity/antigravity_request_builder.h"
#include "providers/antigravity/antigravity_response_parser.h"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

namespace {

nlohmann::json RequestWithEffort(const std::string& effort) {
    return {
        {"model", "gemini-4-hydrogen"},
        {"messages", nlohmann::json::array(
                         {{{"role", "user"}, {"content", "hi"}}})},
        {"reasoning_effort", effort},
    };
}

}  // namespace

TEST(GeminiTransformTest, HydrogenCarriesThinkingLevelAndModelId) {
    const auto gemini =
        qcode::gemini::convert_openai_to_gemini(RequestWithEffort("high"));
    ASSERT_TRUE(gemini.contains("generationConfig"));
    const auto& config = gemini["generationConfig"];
    ASSERT_TRUE(config.contains("thinkingConfig"));
    EXPECT_EQ(config["thinkingConfig"].value("thinkingLevel", ""), "high");

    // The configured model id is authoritative: no effort-SKU suffix is added.
    const auto envelope = qcode::gemini::wrap_antigravity_envelope(
        gemini, "gemini-4-hydrogen", "test-project");
    EXPECT_EQ(envelope.value("model", ""), "gemini-4-hydrogen");
    EXPECT_EQ(envelope["request"]["generationConfig"]["thinkingConfig"].value(
                  "thinkingLevel", ""),
              "high");
}

TEST(GeminiTransformTest, HydrogenThinkingLevelsFollowEffort) {
    for (const std::string effort : {"low", "medium"}) {
        const auto gemini =
            qcode::gemini::convert_openai_to_gemini(RequestWithEffort(effort));
        EXPECT_EQ(gemini["generationConfig"]["thinkingConfig"].value(
                      "thinkingLevel", ""),
                  effort);
    }
}

TEST(GeminiTransformTest, TransportPrefixesAreStripped) {
    for (const std::string model :
         {"google/gemini-4-hydrogen", "models/gemini-4-hydrogen",
          "antigravity-gemini-4-hydrogen"}) {
        const auto envelope = qcode::gemini::wrap_antigravity_envelope(
            qcode::gemini::convert_openai_to_gemini(RequestWithEffort("high")),
            model);
        EXPECT_EQ(envelope.value("model", ""), "gemini-4-hydrogen");
    }
}

TEST(GeminiTransformTest, OffEffortSendsNoThinkingConfig) {
    const auto gemini =
        qcode::gemini::convert_openai_to_gemini(RequestWithEffort("off"));
    ASSERT_TRUE(gemini.contains("generationConfig"));
    EXPECT_FALSE(gemini["generationConfig"].contains("thinkingConfig"));
}


// ── Antigravity envelope: prompt-cache contract ─────────────────────────────
// Gemini/Antigravity caches an implicit *prefix* of the request, so every
// byte before the first differing token must be identical between steps. Only
// the envelope's requestId is allowed to vary per request (probe artifacts
// j6_cache_probe.py: random requestId vs stable sessionId/requestId made no
// difference to cachedContentTokenCount, so no sessionId is added here).
namespace {

constexpr const char* kHydrogen = "gemini-4-hydrogen-sonar";

qcode::GenerateOptions CacheTestOptions() {
    qcode::GenerateOptions opts(kHydrogen, "You are a cacheable system prompt.",
                                "Reply with OK.");
    opts.session_id = "ses_1795937025491b5k87x";
    return opts;
}

}  // namespace

TEST(AntigravityEnvelopeTest, OnlyRequestIdVariesBetweenSteps) {
    qcode::antigravity::AntigravityRequestBuilder builder("rising-fact-p41fc");
    auto first = builder.build_request_json(CacheTestOptions());
    auto second = builder.build_request_json(CacheTestOptions());

    ASSERT_TRUE(first.contains("requestId"));
    ASSERT_TRUE(second.contains("requestId"));
    EXPECT_NE(first["requestId"], second["requestId"]);

    first.erase("requestId");
    second.erase("requestId");
    EXPECT_EQ(first.dump(), second.dump());
    // The cacheable payload itself carries no per-request freshness.
    EXPECT_TRUE(first["request"].contains("systemInstruction"));
    EXPECT_TRUE(first["request"].contains("contents"));
}

TEST(AntigravityEnvelopeTest, NoCacheControlOrSessionFieldsAreInjected) {
    // cache_control is rejected with HTTP 400 by this endpoint and a
    // request.sessionId showed no cached-token gain in the probe, so neither
    // may appear on the wire by accident.
    qcode::antigravity::AntigravityRequestBuilder builder("rising-fact-p41fc");
    const auto envelope = builder.build_request_json(CacheTestOptions());
    const std::string dump = envelope.dump();
    EXPECT_EQ(dump.find("cache_control"), std::string::npos);
    EXPECT_FALSE(envelope.contains("sessionId"));
    EXPECT_FALSE(envelope["request"].contains("sessionId"));
    EXPECT_EQ(envelope.value("requestType", ""), "agent");
    EXPECT_EQ(envelope.value("model", ""), kHydrogen);
}

TEST(AntigravityEnvelopeTest, CachedContentTokensReachGenerateResultUsage) {
    // usageMetadata.cachedContentTokenCount from the envelope response must
    // land in GenerateResult::usage.cached_prompt_tokens, which
    // call_usage.cpp:28 turns into cache_read_tokens / cost_cache_read.
    const nlohmann::json response = {
        {"response",
         {{"candidates",
           nlohmann::json::array(
               {{{"content", {{"parts", nlohmann::json::array({{{"text", "OK"}}})}}},
                 {"finishReason", "STOP"}}})},
          {"usageMetadata",
           {{"promptTokenCount", 4096},
            {"candidatesTokenCount", 5},
            {"thoughtsTokenCount", 7},
            {"cachedContentTokenCount", 2048},
            {"totalTokenCount", 4101}}}}}};
    qcode::antigravity::AntigravityResponseParser parser;
    const qcode::GenerateResult result =
        parser.parse_success_completion_response(response);
    EXPECT_EQ(result.usage.prompt_tokens, 4096);
    EXPECT_EQ(result.usage.cached_prompt_tokens, 2048);
    EXPECT_EQ(result.usage.completion_tokens, 12);  // candidates + thoughts
    EXPECT_EQ(result.text, "OK");
}

TEST(GeminiTransformTest, NormalizedUsageCarriesCachedTokens) {
    const nlohmann::json response = {
        {"response",
         {{"candidates",
           nlohmann::json::array(
               {{{"content", {{"parts", nlohmann::json::array({{{"text", "OK"}}})}}},
                 {"finishReason", "STOP"}}})},
          {"usageMetadata",
           {{"promptTokenCount", 1000},
            {"candidatesTokenCount", 1},
            {"cachedContentTokenCount", 640},
            {"totalTokenCount", 1001}}}}}};
    const auto normalized = qcode::gemini::normalize_gemini_response(response);
    ASSERT_TRUE(normalized.contains("usage"));
    EXPECT_EQ(normalized["usage"]["prompt_tokens"], 1000);
    EXPECT_EQ(normalized["usage"]["prompt_tokens_details"]["cached_tokens"], 640);
}
