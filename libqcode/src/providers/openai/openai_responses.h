#pragma once

#include <nlohmann/json.hpp>

namespace qcode {
namespace openai {

// Chat Completions JSON -> OpenAI Responses API payload.
// When `codex` is true, apply the ChatGPT Codex backend wire contract
// (store/include/prompt_cache_key/text.verbosity/parallel_tool_calls and the
// non-standard parameters it rejects).
nlohmann::json to_responses_request(const nlohmann::json& request,
                                    bool codex = false);

}  // namespace openai
}  // namespace qcode
