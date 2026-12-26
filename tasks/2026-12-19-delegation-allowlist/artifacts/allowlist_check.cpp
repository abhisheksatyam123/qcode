#include <qcode/config/provider_info.h>
#include <qcode/tools/task_target.h>
#include <qcode/transform/gemini_transform.h>
#include <cstdio>
#include <string>
#include <vector>
using namespace qcode;
static int fails = 0;
static void check(bool ok, const std::string& what) {
  std::printf("%s  %s\n", ok ? "PASS" : "FAIL", what.c_str());
  if (!ok) ++fails;
}
static ModelInfo M(const char* id) { ModelInfo m; m.id = id; m.tool_call = true; return m; }
static std::string wire_id(const char* model, const char* level) {
  nlohmann::json req = {{"generationConfig", {{"thinkingConfig", {{"thinkingLevel", level}}}}}};
  return gemini::wrap_antigravity_envelope(std::move(req), model).at("model").get<std::string>();
}
int main() {
  for (auto id : {"gemini-4-neon", "gemini-helium", "claude-opus-5-5", "claude-sonnet-5-5",
                  "gemini-4-neon-xhigh", "gemini-helium-low", "gemini-helium-xhigh",
                  "claude-opus-5-5-high", "antigravity-gemini-4-neon", "models/gemini-helium-medium"})
    check(gemini::is_supported_antigravity_model(id), std::string("supported: ") + id);
  for (auto id : {"gemini-4-hydrogen", "gemini-4-hydrogen-sonar", "gemini-4-helium",
                  "claude-opus-5-5-xhigh", "gemini-helium-foo", "claude-haiku-5-5", ""})
    check(!gemini::is_supported_antigravity_model(id), std::string("unsupported: ") + id);

  check(wire_id("gemini-helium", "LOW") == "gemini-helium-low", "wire gemini-helium LOW");
  check(wire_id("gemini-helium", "MEDIUM") == "gemini-helium-medium", "wire gemini-helium MEDIUM");
  check(wire_id("gemini-helium", "HIGH") == "gemini-helium-high", "wire gemini-helium HIGH");
  check(wire_id("gemini-helium", "XHIGH") == "gemini-helium-xhigh", "wire gemini-helium XHIGH");
  check(wire_id("gemini-4-helium", "HIGH") == "gemini-helium-high", "wire alias gemini-4-helium HIGH");
  check(wire_id("gemini-4-helium-high", "XHIGH") == "gemini-helium-xhigh", "wire alias gemini-4-helium-high XHIGH");
  check(wire_id("gemini-4-neon", "XHIGH") == "gemini-4-neon-xhigh", "wire gemini-4-neon XHIGH");

  ProviderInfo ag; ag.id = "antigravity"; ag.name = "Antigravity"; ag.api_key = "t";
  ag.models = {M("gemini-4-neon"), M("gemini-4-hydrogen"), M("gemini-helium"),
               M("claude-opus-5-5"), M("claude-sonnet-5-5")};
  std::vector<ProviderInfo> provs{ag};
  auto ok = [&](const char* spec) {
    auto t = resolve_subagent_target(spec, provs, "antigravity", "gemini-4-neon");
    return t.provider != nullptr && t.error.empty();
  };
  for (auto s : {"antigravity:gemini-4-neon", "antigravity:gemini-helium",
                 "antigravity:claude-opus-5-5", "antigravity:claude-sonnet-5-5", "gemini-helium"})
    check(ok(s), std::string("delegate ok: ") + s);
  for (auto s : {"antigravity:gemini-4-hydrogen", "antigravity:gemini-4-helium", "gemini-4-hydrogen"})
    check(!ok(s), std::string("delegate rejected: ") + s);

  std::printf("\n%d failure(s)\n", fails);
  return fails ? 1 : 0;
}
