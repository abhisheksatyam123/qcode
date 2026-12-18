#include "antigravity_request_builder.h"

#include <qcode/transform/gemini_transform.h>
#include <qcode/core/logger.h>
#include "providers/openai/openai_request_builder.h"

namespace qcode {
namespace antigravity {

namespace {
// opencode.json settings the OpenAI-shaped inner request drops.
qcode::gemini::GeminiOptions gemini_options(const GenerateOptions& options) {
  return {.type = options.thinking_type.value_or(""),
          .display = options.thinking_display.value_or(""),
          .budget_tokens = options.budget_tokens.value_or(0),
          .max_output_tokens = options.max_tokens.value_or(0)};
}
}  // namespace

nlohmann::json AntigravityRequestBuilder::build_request_json(
    const GenerateOptions& options) {
  // Reuse the OpenAI message/tool/parameter assembly, then translate to the
  // Gemini generateContent shape and wrap in the Antigravity envelope.
  openai::OpenAIRequestBuilder inner;
  auto gemini_req = qcode::gemini::convert_openai_to_gemini(
      inner.build_request_json(options), gemini_options(options));
  // The CLI marks the system instruction as a user-role Content and carries
  // the conversation id in request.sessionId. Both are optional for the API
  // but mirror the captured wire format and keep session affinity stable.
  if (gemini_req.contains("systemInstruction") &&
      gemini_req["systemInstruction"].is_object()) {
    gemini_req["systemInstruction"]["role"] = "user";
  }
  if (!options.session_id.empty()) {
    gemini_req["sessionId"] = options.session_id;
  }
  return qcode::gemini::wrap_antigravity_envelope(std::move(gemini_req),
                                                  options.model, project_id_);
}

httplib::Headers AntigravityRequestBuilder::build_headers(
    const providers::ProviderConfig& config) {
  httplib::Headers headers;

  if (!config.api_key.empty()) {
    headers.emplace(config.auth_header_name,
                    config.auth_header_prefix + config.api_key);
  }

  // Matches the Antigravity CLI's consumer aidev_client UA. Older hub/semver
  // UAs do not unlock the effort-suffixed Gemini 4 / Claude 5.5 SKUs.
  headers.emplace(
      "User-Agent",
      "antigravity/cli/1.5.32 (aidev_client; os_type=linux; arch=amd64; "
      "cl=1045645575; auth_method=consumer)");

  for (const auto& [key, value] : config.extra_headers) {
    headers.emplace(key, value);
  }
  return headers;
}

}  // namespace antigravity
}  // namespace qcode
