#include "openai_responses.h"

#include <qcode/transform/provider_transform.h>

#include <algorithm>
#include <cctype>
#include <optional>
#include <string>

namespace qcode {
namespace openai {

nlohmann::json to_responses_request(const nlohmann::json& request,
                                    bool codex) {
  const auto json_string_or_dump = [](const nlohmann::json& value,
                                      const std::string& fallback) {
    if (value.is_string()) return value.get<std::string>();
    if (value.is_null() || value.is_discarded()) return fallback;
    return value.dump();
  };

  // OpenCode openai-responses.ts: user = [{input_text}], assistant =
  // [{output_text}]. A bare string or null is rejected as
  // `input[n].content` "did not match any supported type".
  const auto responses_content =
      [](const std::string& role,
         const nlohmann::json& content) -> std::optional<nlohmann::json> {
    const char* part_type =
        role == "assistant" ? "output_text" : "input_text";
    if (content.is_null()) return std::nullopt;
    if (content.is_string()) {
      const auto text = content.get<std::string>();
      if (text.empty()) return std::nullopt;
      // OpenCode keeps system as a plain string (joinText).
      if (role == "system") return std::optional<nlohmann::json>{content};
      return nlohmann::json::array({{{"type", part_type}, {"text", text}}});
    }
    if (content.is_array()) {
      nlohmann::json parts = nlohmann::json::array();
      for (const auto& part : content) {
        if (part.is_string()) {
          const auto text = part.get<std::string>();
          if (!text.empty()) {
            parts.push_back({{"type", part_type}, {"text", text}});
          }
          continue;
        }
        if (!part.is_object()) continue;
        // Image attachments: pass Responses-shape image parts through and
        // lift chat-completions image_url parts into input_image (the text
        // extraction below would drop them as empty).
        const auto ptype = part.value("type", "");
        if (ptype == "input_image") {
          parts.push_back(part);
          continue;
        }
        if (ptype == "image_url") {
          std::string url;
          if (part.contains("image_url") && part["image_url"].is_object()) {
            url = part["image_url"].value("url", "");
          } else if (part.contains("image_url") &&
                     part["image_url"].is_string()) {
            url = part["image_url"].get<std::string>();
          }
          if (!url.empty()) {
            parts.push_back({{"type", "input_image"}, {"image_url", url}});
          }
          continue;
        }
        std::string text;
        if (part.contains("text") && part["text"].is_string()) {
          text = part["text"].get<std::string>();
        } else if (part.contains("content") && part["content"].is_string()) {
          text = part["content"].get<std::string>();
        }
        if (text.empty()) continue;
        const auto type = part.value("type", "");
        if (type == "input_text" || type == "output_text") {
          parts.push_back({{"type", type}, {"text", text}});
        } else {
          parts.push_back({{"type", part_type}, {"text", text}});
        }
      }
      if (parts.empty()) return std::nullopt;
      return parts;
    }
    return nlohmann::json::array(
        {{{"type", part_type}, {"text", content.dump()}}});
  };

  nlohmann::json responses{{"model", request["model"]},
                           {"input", nlohmann::json::array()}};
  for (const auto& message : request["messages"]) {
    const auto role = message.value("role", "");
    if (role == "tool") {
      responses["input"].push_back(
          {{"type", "function_call_output"},
           {"call_id", ProviderTransform::canonicalize_tool_call_id(message.value("tool_call_id", ""))},
           {"output", message.contains("content")
                          ? json_string_or_dump(message["content"], "")
                          : ""}});
      continue;
    }
    if (message.contains("content")) {
      if (auto parts = responses_content(role, message["content"])) {
        responses["input"].push_back(
            {{"role", role}, {"content", std::move(*parts)}});
      }
    }
    if (message.contains("tool_calls")) {
      for (const auto& call : message["tool_calls"]) {
        const auto& function = call.contains("function")
                                   ? call["function"]
                                   : nlohmann::json::object();
        const auto arguments =
            function.contains("arguments")
                ? json_string_or_dump(function["arguments"], "{}")
                : "{}";
        responses["input"].push_back({{"type", "function_call"},
                                      {"call_id", ProviderTransform::canonicalize_tool_call_id(call.value("id", ""))},
                                      {"name", function.value("name", "")},
                                      {"arguments", arguments}});
      }
    }
  }
  if (request.contains("max_completion_tokens")) {
    responses["max_output_tokens"] = request["max_completion_tokens"];
  } else if (request.contains("max_output_tokens")) {
    responses["max_output_tokens"] = request["max_output_tokens"];
  }
  // ChatGPT's Codex backend rejects sampling parameters outright (HTTP 400
  // "Unsupported parameter"), so never copy them there.
  if (!codex && request.contains("temperature")) {
    responses["temperature"] = request["temperature"];
  }
  if (!codex && request.contains("top_p")) responses["top_p"] = request["top_p"];
  if (request.contains("reasoning_effort")) {
    responses["reasoning"] = {{"effort", request["reasoning_effort"]}};
  }
  // The builder already assembled reasoning:{effort, summary} for this
  // transport; prefer it so the summary survives the chat -> responses
  // lowering.
  if (request.contains("reasoning") && request["reasoning"].is_object()) {
    responses["reasoning"] = request["reasoning"];
  }
  if (responses.contains("reasoning") && responses["reasoning"].is_object() &&
      responses["reasoning"].contains("effort") &&
      responses["reasoning"]["effort"].is_string()) {
    std::string effort = responses["reasoning"]["effort"].get<std::string>();
    std::transform(effort.begin(), effort.end(), effort.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    responses["reasoning"]["effort"] = std::move(effort);
  }
  if (request.contains("tools")) {
    responses["tools"] = nlohmann::json::array();
    for (const auto& tool : request["tools"]) {
      if (tool.contains("function")) {
        const auto& function = tool["function"];
        nlohmann::json tool = {
            {"type", "function"},
            {"name", function.value("name", "")},
            {"description", function.value("description", "")},
            {"parameters",
             function.value("parameters", nlohmann::json::object())}};
        if (function.contains("strict")) {
          tool["strict"] = function["strict"];
        }
        responses["tools"].push_back(std::move(tool));
      } else {
        responses["tools"].push_back(tool);
      }
    }
  }
  if (request.contains("stream")) {
    responses["stream"] = request["stream"];
  }
  if (request.contains("tool_choice")) {
    auto tool_choice = request["tool_choice"];
    // Responses expects the flat function tool choice, while the chat-shaped
    // builder emits {type:"function", function:{name}}. Flatten before send.
    if (tool_choice.is_object() && tool_choice.value("type", "") == "function" &&
        tool_choice.contains("function") && tool_choice["function"].is_object()) {
      nlohmann::json flat = {{"type", "function"}};
      if (tool_choice["function"].contains("name")) {
        flat["name"] = tool_choice["function"]["name"];
      }
      tool_choice = std::move(flat);
    }
    responses["tool_choice"] = std::move(tool_choice);
  }
  if (request.contains("promptCacheKey")) {
    responses["promptCacheKey"] = request["promptCacheKey"];
  }
  if (request.contains("prompt_cache_key")) {
    responses["prompt_cache_key"] = request["prompt_cache_key"];
  }
  if (codex) {
    // Match the Codex CLI's Responses request envelope.
    responses["stream"] = true;
    responses["store"] = false;
    responses["include"] = nlohmann::json::array({"reasoning.encrypted_content"});
    responses["parallel_tool_calls"] = false;
    if (!responses.contains("text") || !responses["text"].is_object()) {
      responses["text"] = nlohmann::json::object();
    }
    if (!responses["text"].contains("verbosity")) {
      responses["text"]["verbosity"] = "low";
    }
    if (responses.contains("reasoning") && responses["reasoning"].is_object() &&
        !responses["reasoning"].contains("context")) {
      responses["reasoning"]["context"] = "all_turns";
    }
    for (const char* key :
         {"temperature", "top_p", "seed", "frequency_penalty",
          "presence_penalty", "user", "stream_options"}) {
      responses.erase(key);
    }
  }
  return responses;
}

}  // namespace openai
}  // namespace qcode
