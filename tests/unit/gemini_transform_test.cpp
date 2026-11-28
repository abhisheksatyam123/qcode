#include <qcode/transform/gemini_transform.h>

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
