#include "providers/internal/opencode_zen_headers.h"
#include "openai_client.h"

#include <qcode/core/logger.h>
#include <qcode/providers/openai.h>
#include <qcode/transform/provider_transform.h>
#include <qcode/providers/zen_route.h>
#include "openai_request_builder.h"
#include "openai_response_parser.h"
#include "openai_stream.h"

#include <algorithm>
#include <memory>

namespace qcode {

namespace {
bool has_version_suffix(const std::string& base_url) {
  return base_url.ends_with("/v1") || base_url.ends_with("/v1/");
}

std::string compute_completions_path(const std::string& base_url,
                                     bool use_responses = false,
                                     const std::string& override_path = {}) {
  if (!override_path.empty()) {
    return override_path.front() == '/' ? override_path : "/" + override_path;
  }
  if (base_url.find("qualcomm.com") != std::string::npos) {
    return "/responses";
  }
  const std::string resource =
      use_responses ? "/responses" : "/chat/completions";
  return has_version_suffix(base_url) ? resource : "/v1" + resource;
}

httplib::Headers make_headers(
    const std::map<std::string, std::string>& headers) {
  httplib::Headers result;
  for (const auto& [name, value] : headers) result.emplace(name, value);
  return result;
}
}

namespace openai {

OpenAIClient::OpenAIClient(const std::string& api_key,
                           const std::string& base_url)
    : BaseProviderClient(
          providers::ProviderConfig{
              .api_key = api_key,
              .base_url = base_url,
              .completions_endpoint_path = compute_completions_path(base_url),
              .auth_header_name = "Authorization",
              .auth_header_prefix = "Bearer ",
              .extra_headers = {}},
          std::make_unique<OpenAIRequestBuilder>(),
          std::make_unique<OpenAIResponseParser>()) {
  request_builder_->set_base_url(base_url);
  LOG_DEBUG("OpenAI client initialized with base_url: {}",
                        base_url);
}

OpenAIClient::OpenAIClient(const std::string& api_key,
                           const std::string& base_url,
                           const retry::RetryConfig& retry_config)
    : BaseProviderClient(
          providers::ProviderConfig{
              .api_key = api_key,
              .base_url = base_url,
              .completions_endpoint_path = compute_completions_path(base_url),
              .auth_header_name = "Authorization",
              .auth_header_prefix = "Bearer ",
              .extra_headers = {},
              .retry_config = retry_config},
          std::make_unique<OpenAIRequestBuilder>(),
          std::make_unique<OpenAIResponseParser>()) {
  request_builder_->set_base_url(base_url);
  LOG_DEBUG(
      "OpenAI client initialized with base_url: {} and custom retry config",
      base_url);
}

OpenAIClient::OpenAIClient(
    const std::string& api_key, const std::string& base_url,
    bool use_responses, const std::map<std::string, std::string>& headers)
    : OpenAIClient(api_key, base_url,
                   CompatibleOptions{.base_url = base_url,
                                     .protocol = use_responses
                                                     ? "responses"
                                                     : "chat_completions",
                                     .headers = headers}) {}

OpenAIClient::OpenAIClient(const std::string& api_key,
                           const std::string& base_url,
                           const CompatibleOptions& options)
    : BaseProviderClient(
          providers::ProviderConfig{
              .api_key = api_key,
              .base_url = base_url,
              .completions_endpoint_path = compute_completions_path(
                  base_url, options.protocol == "responses",
                  options.completions_path),
              .auth_header_name =
                  options.protocol == "google" &&
                          options.base_url.find("opencode.ai") ==
                              std::string::npos
                      ? "x-goog-api-key"
                      : "Authorization",
              .auth_header_prefix =
                  options.protocol == "google" &&
                          options.base_url.find("opencode.ai") ==
                              std::string::npos
                      ? ""
                      : "Bearer ",
              .extra_headers = make_headers(options.headers),
              .codex = options.codex ||
                       ProviderTransform::is_codex_url(
                           options.base_url.empty() ? base_url
                                                    : options.base_url),
              .retry_config = options.retry_config},
          std::make_unique<OpenAIRequestBuilder>(
              options.protocol == "responses" || options.codex ||
                  ProviderTransform::is_codex_url(options.base_url.empty()
                                                      ? base_url
                                                      : options.base_url),
              options.codex ||
                  ProviderTransform::is_codex_url(options.base_url.empty()
                                                      ? base_url
                                                      : options.base_url)),
          std::make_unique<OpenAIResponseParser>()) {
  request_builder_->set_base_url(base_url);
  request_builder_->set_wire_protocol(options.protocol);
  wire_protocol_ = options.protocol.empty() ? "chat_completions" : options.protocol;
  codex_ = config_.codex;
  LOG_INFO("OpenAI client path={} protocol={} base={}",
           config_.completions_endpoint_path, options.protocol, base_url);
}

GenerateResult OpenAIClient::generate_text(const GenerateOptions& options) {
  if (providers::is_opencode_zen_url(config_.base_url) || codex_) {
    StreamOptions stream_opts(options);
    auto stream = stream_text(stream_opts);
    GenerateResult result;
    result.model = options.model;
    std::string text;
    std::string reasoning;
    Usage usage;
    FinishReason finish_reason = kFinishReasonStop;
    std::vector<ToolCall> tool_calls;

    for (const auto& event : stream) {
      if (event.is_text_delta()) {
        text += event.text_delta;
      } else if (event.is_reasoning_delta()) {
        reasoning += event.text_delta;
      } else if (event.is_tool_call()) {
        try {
          nlohmann::json args = nlohmann::json::parse(event.tool_payload);
          tool_calls.emplace_back(event.tool_call_id, event.tool_name,
                                  std::move(args), event.metadata.value_or(""));
        } catch (...) {
          tool_calls.emplace_back(event.tool_call_id, event.tool_name,
                                  nlohmann::json::object(),
                                  event.metadata.value_or(""));
        }
      } else if (event.is_finish()) {
        if (event.usage) usage = *event.usage;
        if (event.finish_reason) finish_reason = *event.finish_reason;
      } else if (event.is_error()) {
        return GenerateResult(event.error.value_or("Stream error"));
      }
    }

    result.text = std::move(text);
    if (!reasoning.empty()) result.reasoning = std::move(reasoning);
    result.usage = usage;
    if (!tool_calls.empty()) {
      finish_reason = kFinishReasonToolCalls;
      result.tool_calls = std::move(tool_calls);
      std::vector<ToolCallContentPart> parts;
      for (const auto& tc : result.tool_calls) {
        parts.emplace_back(tc.id, tc.tool_name, tc.arguments, tc.thought_signature);
      }
      result.response_messages.push_back(
          Message::assistant_with_tools(result.text, parts));
    } else {
      result.response_messages.push_back(Message::assistant(result.text));
    }
    result.finish_reason = finish_reason;
    return result;
  }
  return BaseProviderClient::generate_text(options);
}

StreamResult OpenAIClient::stream_text(const StreamOptions& options) {
  LOG_DEBUG(
      "Starting text streaming - model: {}, prompt length: {}", options.model,
      options.prompt.length());

  auto request_json = request_builder_->build_stream_request_json(options);
  auto headers = request_builder_->build_headers(config_);
  headers.emplace("Accept", "text/event-stream");

  const auto protocol =
      (wire_protocol_ == "google") ? StreamProtocol::kGeminiEnvelope : StreamProtocol::kOpenAI;
  auto impl = std::make_unique<OpenAIStreamImpl>(protocol);
  const auto stream_path = zen_stream_path(config_.completions_endpoint_path);
  impl->start_stream(config_.base_url + stream_path, headers, request_json);

  LOG_INFO("Text streaming started - model: {}", options.model);
  return StreamResult(std::move(impl));
}

std::string OpenAIClient::provider_name() const {
  return "openai";
}

std::vector<std::string> OpenAIClient::supported_models() const {
  return {};
}

bool OpenAIClient::supports_model(const std::string& model_name) const {
  return !model_name.empty();
}

std::string OpenAIClient::config_info() const {
  return "OpenAI API (base_url: " + config_.base_url + ")";
}

std::string OpenAIClient::default_model() const {
  return models::kDefaultModel;
}

bool OpenAIClient::supports_tool_streaming() const {
  // Chat completions everywhere; Responses on Zen/Codex, whose
  // generate_text() already reads this same stream. Not the Gemini envelope.
  return wire_protocol_ == "chat_completions" ||
         (wire_protocol_ == "responses" &&
          (providers::is_opencode_zen_url(config_.base_url) || codex_));
}

}  // namespace openai
}  // namespace qcode
