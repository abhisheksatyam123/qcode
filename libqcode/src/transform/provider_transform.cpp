#include <qcode/transform/provider_transform.h>
#include <qcode/core/logger.h>
#include <qcode/core/utf8.h>
#include <qcode/providers/zen_route.h>
#include <qcode/tools/image_tool.h>
#include <qcode/vision/image_fit.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <iterator>
#include <ranges>
#include <set>
#include <string>
#include <string_view>
#include <unordered_set>
#include <functional>

namespace qcode {
namespace ProviderTransform {

// ── Helpers ──

static std::string to_lower(std::string_view s) {
  std::string out(s);
  std::ranges::transform(out, out.begin(), [](char c) {
    return static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  });
  return out;
}

static bool contains(std::string_view s, std::string_view sub) {
  return to_lower(s).find(to_lower(sub)) != std::string::npos;
}

// ── Reasoning variants ──
// Ported from opencode's transform.ts reasoningVariants/effortVariants and the
// @ai-sdk/openai-compatible fallback (WIDELY_SUPPORTED_EFFORTS + max for
// deepseek-v4).

bool is_reasoning_model_id(std::string_view model_id) {
  const auto id = to_lower(model_id);
  static constexpr std::array<std::string_view, 21> kNeedles{
      "muse-spark", "ox-alpha", "x-preview-f-free", "deepseek-v4",
      "gpt-5",      "grok",     "gemini-3",         "gemini-2.5",
      "thinking",   "kimi-k",   "claude",           "composer",
      "nemotron",   "fable",    "minimax",          "glm-5",
      "mimo",       "longcat",  "beam",             "exo",
      "big-pickle",
  };
  return std::ranges::any_of(
      kNeedles, [&](std::string_view needle) { return id.find(needle) != std::string::npos; });
}

void apply_reasoning_defaults(ModelInfo& model) {
  // Honor the header contract: ids that think even when the catalog omitted
  // reasoning=true (Grok, GPT-5, Claude, ...) are marked as reasoners so the
  // /variant picker and default-effort flow work without explicit config.
  if (!model.reasoning && (is_reasoning_model_id(model.id) ||
                            is_reasoning_model_id(model.name))) {
    model.reasoning = true;
  }
  if (model.reasoning && model.reasoning_efforts.empty()) {
    model.reasoning_efforts = {"low", "medium", "high"};
  }
  if (model.reasoning && model.reasoning_field.empty()) {
    model.reasoning_field = "reasoning_content";
  }
}

std::vector<std::string> reasoning_variants(const ModelInfo& model) {
  if (!model.reasoning_efforts.empty()) return model.reasoning_efforts;
  if (model.reasoning) return {"low", "medium", "high"};
  return {};
}

const VariantInfo* find_variant(const ModelInfo& model, std::string_view id) {
  for (const auto& variant : model.variants) {
    if (variant.id == id) return &variant;
  }
  return nullptr;
}

std::string variant_wire_effort(const ModelInfo& model, std::string_view id) {
  if (id.empty() || id == "off") return {};
  if (const auto* variant = find_variant(model, id);
      variant != nullptr && !variant->effort.empty()) {
    return variant->effort;
  }
  return std::string{id};
}

std::string default_variant(const ModelInfo& model) {
  if (!model.reasoning) return "off";
  const auto efforts = reasoning_variants(model);
  if (!model.reasoning_default.empty()) {
    if (model.reasoning_default == "off" && model.thinking_allow_off) return "off";
    if (std::ranges::find(efforts, model.reasoning_default) != efforts.end()) {
      return model.reasoning_default;
    }
  }
  if (efforts.empty()) return "off";
  return efforts.front();
}

namespace {
// Effort ordering used to snap an unsupported request onto the model's list.
constexpr std::array<std::string_view, 7> kEffortLadder{
    "minimal", "low", "medium", "high", "xhigh", "max", "ultra"};

int ladder_rank(std::string_view effort) {
  for (size_t i = 0; i < kEffortLadder.size(); ++i) {
    if (kEffortLadder[i] == effort) return static_cast<int>(i);
  }
  return -1;
}
}  // namespace

std::string clamp_variant(const ModelInfo& model, std::string_view requested) {
  if (requested.empty() || requested == "off") {
    return model.thinking_allow_off ? "off" : default_variant(model);
  }
  const auto allowed = reasoning_variants(model);
  if (allowed.empty()) return std::string{requested};
  if (std::ranges::find(allowed, requested) != allowed.end()) {
    return std::string{requested};
  }
  const int rank = ladder_rank(requested);
  if (rank >= 0) {
    // Nearest lower advertised level first, then the nearest higher one.
    for (int r = rank - 1; r >= 0; --r) {
      const auto it = std::ranges::find(allowed, kEffortLadder[r]);
      if (it != allowed.end()) return *it;
    }
    for (int r = rank + 1; r < static_cast<int>(kEffortLadder.size()); ++r) {
      const auto it = std::ranges::find(allowed, kEffortLadder[r]);
      if (it != allowed.end()) return *it;
    }
  }
  const std::string fallback = default_variant(model);
  if (fallback != "off" &&
      std::ranges::find(allowed, fallback) != allowed.end()) {
    return fallback;
  }
  return allowed.front();
}

static std::vector<std::string> variant_cycle(const ModelInfo& model) {
  std::vector<std::string> ids;
  if (model.thinking_allow_off) ids.emplace_back("off");
  std::ranges::copy_if(reasoning_variants(model), std::back_inserter(ids),
                       [](const std::string& effort) {
                         return !effort.empty() && effort != "off";
                       });
  if (ids.empty()) ids.emplace_back("off");
  return ids;
}

bool is_allowed_variant(const ModelInfo& model, std::string_view requested) {
  if (requested == "off") return model.thinking_allow_off;
  const auto allowed = reasoning_variants(model);
  return std::ranges::find(allowed, requested) != allowed.end();
}

std::string next_variant(const ModelInfo& model, std::string_view current) {
  const auto ids = variant_cycle(model);
  const std::string cur = current.empty() ? "off" : std::string{current};
  if (const auto it = std::ranges::find(ids, cur); it != ids.end()) {
    const auto idx = static_cast<std::size_t>(it - ids.begin());
    return ids[(idx + 1) % ids.size()];
  }
  return ids.front();
}

std::string resolve_session_variant(const ModelInfo& model,
                                    std::string_view current) {
  if (current.empty()) return default_variant(model);
  return clamp_variant(model, current);
}

// ── Chat transport flavors ──

ChatTransport chat_transport_for(std::string_view base_url) {
  const std::string url = to_lower(base_url);
  if (url.find("openrouter.ai") != std::string::npos) return ChatTransport::kOpenRouter;
  if (url.find("opencode.ai") != std::string::npos) {
    // Go lives under /zen/go/ (legacy) or /inference/go/ (current). It shares
    // Zen's wire quirks but must never remap catalog ids: Go validates ids
    // like hy3, longcat-2.0 and muse-spark-1.2-contributor verbatim.
    if (url.find("/go/") != std::string::npos) return ChatTransport::kOpenCodeGo;
    return ChatTransport::kOpenCodeZen;
  }
  if (url.find("api.openai.com") != std::string::npos) return ChatTransport::kOpenAI;
  return ChatTransport::kCompatible;
}

static std::string trim_copy(std::string model_id) {
  while (!model_id.empty() &&
         (model_id.front() == ' ' || model_id.front() == '\t')) {
    model_id.erase(model_id.begin());
  }
  while (!model_id.empty() &&
         (model_id.back() == ' ' || model_id.back() == '\t')) {
    model_id.pop_back();
  }
  return model_id;
}

std::string zen_wire_model_id(std::string model_id) {
  // Trim whitespace — an empty/blank id is what Zen renders as
  // "Model  is not supported" (401 ModelError).
  model_id = trim_copy(std::move(model_id));
  if (model_id.empty()) return {};

  const std::string lower = to_lower(model_id);
  static constexpr const char* kPrefix = "opencode/";
  if (lower.starts_with(kPrefix)) {
    model_id = model_id.substr(std::char_traits<char>::length(kPrefix));
  }

  const std::string id = to_lower(model_id);
  // Retired Zen ids answer 400 ModelError / 410 ModelDeprecated. Snap them
  // onto ids the current free pool accepts so old sessions and configs keep
  // working. Live chat free pool (GET /zen/v1/models, 2026-11-03):
  //   big-pickle, beam-free, flint-40b-free, mimo-v2.6-flash-free,
  //   nemotron-3.5-super-vl-free, nemotron-3.5-lightning-free,
  //   deepseek-v4.1-flash-free, glm-5.3-flash-free, pulse-alpha-free.
  // (jev-1.13-free uses the separate SystemOne API and is not chat.)
  if (contains(id, "ox-alpha") || contains(id, "ox alpha") ||
      contains(id, "x-preview-f-free") || contains(id, "x-preview-f")) {
    return "big-pickle";
  }
  // Zen's own 410 said space-bunny-free -> minimax-m3.1-flash-free, but that
  // id left the free pool for Go; keep old sessions on a live free model.
  // mimo-v2.5-free -> mimo-v2.6-flash-free is still valid.
  if (contains(id, "space-bunny")) return "big-pickle";
  if (contains(id, "mimo-v2.5") || contains(id, "mimo-v2-5") ||
      contains(id, "mimo-v2-flash-free") ||
      contains(id, "mimo-v2-omni-free")) {
    return "mimo-v2.6-flash-free";
  }
  if (contains(id, "minimax-m2.1-free") ||
      contains(id, "minimax-m2.5-free") ||
      contains(id, "minimax-m3-free") ||
      contains(id, "minimax-m3.1-flash-free")) {
    // MiniMax ids moved to Go; Zen free callers get the generic free model.
    return "big-pickle";
  }
  if (contains(id, "glm-4.7-free") || contains(id, "glm-5-free")) {
    return "glm-5.3-flash-free";
  }
  if (contains(id, "deepseek-v4-flash-free")) {
    return "deepseek-v4.1-flash-free";
  }
  if (contains(id, "longcat-2.0") || contains(id, "longcat-2.5")) {
    return "flint-40b-free";
  }
  if (contains(id, "nemotron-3-super")) {
    return "nemotron-3.5-lightning-free";
  }
  if (contains(id, "nemotron-3-ultra")) {
    return "nemotron-3.5-super-vl-free";
  }
  if (contains(id, "exo")) {
    return "nemotron-3.5-super-vl-free";
  }
  // Jev is live but speaks the SystemOne structured-decision API, which
  // qcode's chat path cannot drive; keep old sessions on a chat model.
  if (contains(id, "jev-1.13")) return "big-pickle";
  // Former free models with no free successor: keep the caller in the free
  // pool rather than let the retired id 400.
  if (contains(id, "hy3") || contains(id, "laguna") ||
      contains(id, "fledge") ||
      contains(id, "ling-") || contains(id, "step-5") ||
      contains(id, "north-mini-code") || contains(id, "kimi-k2.5-free") ||
      contains(id, "cat-jam") || contains(id, "ring-2.6") ||
      contains(id, "qwen3.6-plus-free")) {
    return "big-pickle";
  }
  // Paid Zen slugs (muse-spark-1.2/1.3) are already wire ids. Contributor and
  // other free-pool slugs were retired: map them onto the live paid SKU when
  // the alias names one, otherwise keep the caller free.
  if (contains(id, "muse-spark")) {
    // No free Muse Spark remains; never silently bill a free caller.
    if (contains(id, "contributor-free") || id.ends_with("-free")) {
      return "big-pickle";
    }
    if (id == "muse-spark-1.3" || id == "muse-spark-1.3-contributor") {
      return "muse-spark-1.3";
    }
    if (id == "muse-spark-1.2" || id == "muse-spark-1.2-contributor") {
      return "muse-spark-1.2";
    }
    if (id == "muse-spark-1.4" || id == "muse-spark-1.4-contributor") {
      return "muse-spark-1.3";
    }
    if (contains(id, "1.4")) return "muse-spark-1.3";
    if (contains(id, "1.3")) return "muse-spark-1.3";
    if (contains(id, "1.2")) return "muse-spark-1.2";
    return "big-pickle";
  }
  return model_id;
}

std::string opencode_go_wire_model_id(std::string model_id) {
  model_id = trim_copy(std::move(model_id));
  constexpr std::string_view kPrefix = "opencode-go/";
  if (model_id.starts_with(kPrefix)) {
    model_id.erase(0, kPrefix.size());
  }
  return model_id;
}

std::string zen_api_protocol(std::string_view model_id) {
  return wire_protocol_id(
      zen_model_route(zen_wire_model_id(std::string{model_id})).protocol);
}

std::string zen_completions_path(std::string_view model_id) {
  return zen_model_route(zen_wire_model_id(std::string{model_id})).path;
}

std::string opencode_go_api_protocol(std::string_view model_id) {
  return wire_protocol_id(
      zen_model_route(opencode_go_wire_model_id(std::string{model_id}))
          .protocol);
}

std::string opencode_go_completions_path(std::string_view model_id) {
  return zen_model_route(opencode_go_wire_model_id(std::string{model_id})).path;
}

std::string openrouter_wire_model_id(std::string model_id) {
  model_id = trim_copy(std::move(model_id));
  if (model_id.empty()) return {};
  const std::string id = to_lower(model_id);
  if (contains(id, "ox-alpha") || contains(id, "ox alpha") ||
      contains(id, "x-preview-f-free") || contains(id, "x-preview-f")) {
    return "stealth/ox-alpha";
  }
  if (contains(id, "muse-spark")) {
    if (contains(id, "1.1")) return "meta/muse-spark-1.1";
    if (contains(id, "contributor")) return "meta/muse-spark-1.2-contributor";
    return "meta/muse-spark-1.2";
  }
  return model_id;
}

std::string chat_wire_model_id(ChatTransport transport, std::string model_id) {
  if (transport == ChatTransport::kOpenCodeZen) {
    return zen_wire_model_id(std::move(model_id));
  }
  if (transport == ChatTransport::kOpenCodeGo) {
    return opencode_go_wire_model_id(std::move(model_id));
  }
  if (transport == ChatTransport::kOpenRouter) {
    return openrouter_wire_model_id(std::move(model_id));
  }
  return trim_copy(std::move(model_id));
}

std::string cursor_family_id(std::string_view model_id) {
  const std::string id = to_lower(model_id);
  if (id == "auto" || id == "default" || id == "cursor-auto" ||
      id == "cursor-default") {
    return "auto";
  }
  if (id.find("grok-4.6") != std::string::npos ||
      id.find("grok-4-6") != std::string::npos) {
    // Live GetUsableModels lists only cursor- prefixed Grok SKUs
    // (cursor-grok-4.6-{low,medium,high,xhigh}); the bare id 400s with
    // ERROR_BAD_MODEL_NAME, so the family keeps the required prefix.
    return "cursor-grok-4.6";
  }
  if (id.find("opus-5") != std::string::npos ||
      id.find("claude-5-opus") != std::string::npos ||
      id.find("claude-opus-5") != std::string::npos) {
    return "claude-opus-5";
  }
  return {};
}

std::string cursor_picker_id(std::string_view model_id) {
  const auto family = cursor_family_id(model_id);
  if (!family.empty()) return family;

  const std::string id = to_lower(model_id);
  static constexpr std::string_view kSuffixes[] = {
      "-thinking-low", "-thinking-medium", "-thinking-high", "-thinking-max",
      "-xhigh-fast",   "-high-fast",       "-medium-fast",   "-low-fast",
      "-fast",         "-xhigh",           "-high",          "-medium",
      "-low",          "-max",             "-none",
  };
  for (const auto suffix : kSuffixes) {
    if (id.size() > suffix.size() && id.ends_with(suffix)) {
      return std::string{model_id.substr(0, model_id.size() - suffix.size())};
    }
  }
  return std::string{model_id};
}

std::string cursor_wire_model_id(std::string_view model_id,
                                 const std::optional<std::string>& effort) {
  const std::string family = cursor_family_id(model_id);
  const std::string base = family.empty() ? cursor_picker_id(model_id)
                                          : family;

  if (base == "auto" || base == "default" || base == "cursor-auto" ||
      base == "cursor-default") {
    return "default";
  }

  std::string level = effort.value_or("");
  if (level == "off") level.clear();

  if (base.empty()) return std::string{model_id};

  const std::string id = to_lower(base);
  const bool claude = contains(id, "claude") || contains(id, "opus") ||
                      contains(id, "sonnet") || contains(id, "fable") ||
                      contains(id, "haiku");
  const bool grok = contains(id, "grok");

  if (grok) {
    // Agent GetUsableModels lists only cursor- prefixed SKUs; every level
    // (including the default) must be on the slug — the bare id 400s with
    // ERROR_BAD_MODEL_NAME. Medium is the balanced default; max maps onto
    // the xhigh SKU the catalog actually lists.
    if (level.empty()) level = "medium";
    if (level == "max") level = "xhigh";
    if (level == "low" || level == "medium" || level == "high" ||
        level == "xhigh") {
      return "cursor-grok-4.6-" + level;
    }
    return "cursor-grok-4.6-medium";
  }

  // Families without an xhigh SKU fold picker "max" onto high.
  if (level == "max") level = "high";

  if (claude) {
    if (level == "low" || level == "high") {
      return base + "-thinking-" + level;
    }
    return base;
  }

  // Composer / GPT-5.6 / other Agent SKUs use a trailing effort suffix.
  if (level == "low" || level == "medium" || level == "high") {
    return base + "-" + level;
  }
  return base;
}

void apply_reasoning_options(nlohmann::json& body,
                             ChatTransport transport,
                             const std::optional<std::string>& effort) {
  if (!effort.has_value() || effort->empty() || *effort == "off") return;
  if (transport == ChatTransport::kOpenRouter) {
    // transform.ts variants() / reasoningEffort(): { reasoning: { effort } }.
    body["reasoning"] = {{"effort", *effort}};
  } else {
    // @ai-sdk/openai-compatible: { reasoningEffort } → reasoning_effort.
    body["reasoning_effort"] = *effort;
  }
}

std::string interleaved_replay_field(ChatTransport transport,
                                     std::string_view model_id) {
  // OpenCode only injects interleaved.field for openai-compatible, and
  // explicitly skips @openrouter/ai-sdk-provider.
  if (transport == ChatTransport::kOpenRouter) return {};
  std::string wire_id{model_id};
  if (transport == ChatTransport::kOpenCodeZen) {
    // Match the field to the model the retry actually lands on, not the
    // retired alias the session was created with.
    wire_id = zen_wire_model_id(std::move(wire_id));
  }
  if (contains(wire_id, "muse-spark")) return "reasoning";
  return "reasoning_content";
}

void apply_stream_options(nlohmann::json& body,
                          ChatTransport transport,
                          bool stream) {
  if (!stream) return;
  // Upstream openai-chat always sends stream_options.include_usage so cached
  // / reasoning token accounting survives streaming.
  body["stream_options"] = {{"include_usage", true}};
  (void)transport;
}

// ── Model-family-specific defaults ──
// Ported from opencode's ProviderTransform.temperature/topP/topK

std::optional<double> temperature(const Model& model) {
  const std::string id = to_lower(model.name);
  if (contains(id, "qwen")) return 0.55;
  if (contains(id, "claude")) return std::nullopt;
  if (contains(id, "gemini") || contains(id, "glm-4.6") || contains(id, "glm-4.7") || contains(id, "minimax-m2"))
    return 1.0;
  if (contains(id, "kimi-k2"))
    return (contains(id, "thinking") || contains(id, "k2.") || contains(id, "k2p") || contains(id, "k2-5")) ? 1.0 : 0.6;
  return std::nullopt;
}

std::optional<double> top_p(const Model& model) {
  const std::string id = to_lower(model.name);
  if (contains(id, "qwen")) return 1.0;
  if (contains(id, "minimax-m2") || contains(id, "gemini") || contains(id, "kimi-k2.5") ||
      contains(id, "kimi-k2p5") || contains(id, "kimi-k2-5"))
    return 0.95;
  return std::nullopt;
}

std::optional<int> top_k(const Model& model) {
  const std::string id = to_lower(model.name);
  if (contains(id, "minimax-m2")) {
    return (contains(id, "m2.") || contains(id, "m25") || contains(id, "m21")) ? 40 : 20;
  }
  if (contains(id, "gemini")) return 64;
  return std::nullopt;
}

// ── Message normalization ──
// Ported from opencode's ProviderTransform.message() + request-shaping-helpers

static const std::set<std::string> UNSUPPORTED_ROLES = {"tool"};


static std::string hex_u64(uint64_t v) {
  static const char kHex[] = "0123456789abcdef";
  std::string out(16, '0');
  for (int i = 15; i >= 0; --i) {
    out[static_cast<std::size_t>(i)] = kHex[v & 0xf];
    v >>= 4;
  }
  return out;
}

static uint64_t fnv1a64_cont(uint64_t h, std::string_view s) {
  for (unsigned char c : s) {
    h ^= static_cast<uint64_t>(c);
    h *= 1099511628211ull;
  }
  return h;
}

static uint64_t fnv1a64(std::string_view s) {
  return fnv1a64_cont(14695981039346656037ull, s);;
}

std::string canonicalize_tool_call_id(std::string_view id) {
  // OpenAI Responses: call_id length must be <= 64. Claude also rejects
  // punctuation besides _ and -. Always lower to this subset so switching
  // models mid-session does not 400 on a previous provider's id format.
  constexpr std::size_t kMax = 64;
  std::string out;
  out.reserve(std::min(id.size(), kMax));
  for (char ch : id) {
    const unsigned char c = static_cast<unsigned char>(ch);
    if (std::isalnum(c) || ch == '_' || ch == '-') {
      out.push_back(ch);
    } else {
      out.push_back('_');
    }
  }
  if (out.empty()) out = "call";
  if (out.size() <= kMax) return out;
  const std::string hash = hex_u64(fnv1a64(id));
  const std::size_t prefix_len = kMax - 1 - hash.size();
  return out.substr(0, prefix_len) + "_" + hash;
}

static bool is_empty_text(const std::string& t) {
  for (char c : t) if (c != ' ' && c != '\t' && c != '\n' && c != '\r') return false;
  return true;
}

// Tool call arguments and tool results are often JSON objects (bash output,
// file reads). Recursively sanitize strings in place to replace any invalid UTF-8
// or lone surrogates, preventing type_error.316 and type_error.302.
static JsonValue sanitize_json_value(JsonValue value) {
  try {
    utils::sanitize_json_strings(value);
  } catch (...) {
  }
  return value;
}

static bool is_empty_json_text(const JsonValue& value) {
  if (value.is_null()) return true;
  if (value.is_string()) return is_empty_text(value.get<std::string>());
  return false;
}

static bool is_claude_family(const Model& model) {
  const std::string prov = to_lower(model.provider);
  const std::string mid = to_lower(model.name);
  return prov == "anthropic" || prov == "bedrock" || prov == "amazon" ||
         contains(mid, "claude") || contains(mid, "bedrock");
}

static bool is_gemini_family(const Model& model) {
  const std::string prov = to_lower(model.provider);
  const std::string mid = to_lower(model.name);
  return prov == "google" || prov == "gemini" || prov == "antigravity" ||
         contains(mid, "gemini");
}

static bool keep_thought_signature(const Model& model) {
  return is_gemini_family(model);
}

// Reasoning is provider-specific ciphertext or a thought dump. Replaying it on
// a different family 400s (Gemini thought without thoughtSignature, Claude
// thinking without signature, OpenAI-compat rejecting Gemini blobs).
static bool keep_reasoning_part(const Model& model, const ReasoningContentPart& rp) {
  if (is_empty_text(rp.text) && rp.signature.empty()) return false;
  if (is_claude_family(model) || is_gemini_family(model)) {
    return !rp.signature.empty();
  }
  // Muse Spark / Ox Alpha / Grok interleaved: unsigned text only.
  return rp.signature.empty();
}

Messages normalize_messages(Messages messages, const Model& model) {
  const bool claude_like = is_claude_family(model);
  const bool keep_sig = keep_thought_signature(model);

  // Rewrites parts in place and moves the survivors; the only copies are the
  // ones the caller makes when passing an lvalue.
  Messages result;
  result.reserve(messages.size());
  for (auto& msg : messages) {
    MessageContent kept;
    kept.reserve(msg.content.size());
    for (auto& part : msg.content) {
      if (auto* tp = std::get_if<TextContentPart>(&part)) {
        utils::sanitize_utf8_in_place(tp->text);
        // Anthropic/Bedrock empty-filter: drop empty text parts
        if (claude_like && is_empty_text(tp->text)) continue;
      } else if (auto* tc = std::get_if<ToolCallContentPart>(&part)) {
        tc->id = canonicalize_tool_call_id(tc->id);
        tc->arguments = sanitize_json_value(std::move(tc->arguments));
        if (!keep_sig) tc->thought_signature.clear();
      } else if (auto* tr = std::get_if<ToolResultContentPart>(&part)) {
        tr->tool_call_id = canonicalize_tool_call_id(tr->tool_call_id);
        tr->result = sanitize_json_value(std::move(tr->result));
        if (claude_like && is_empty_json_text(tr->result)) continue;
      } else if (auto* rp = std::get_if<ReasoningContentPart>(&part)) {
        utils::sanitize_utf8_in_place(rp->text);
        if (!keep_reasoning_part(model, *rp)) continue;
      } else if (auto* ip = std::get_if<ImageContentPart>(&part)) {
        // Base64 payload: strip whitespace/newlines some encoders insert.
        std::erase_if(ip->data, [](unsigned char c) {
          return c == '\r' || c == '\n' || c == ' ';
        });
        utils::sanitize_utf8_in_place(ip->mime_type);
        utils::sanitize_utf8_in_place(ip->description);
        if (ip->data.empty() || ip->mime_type.rfind("image/", 0) != 0) continue;
        // A long conversation resends every image on every turn, and a provider
        // rejects a history that carries one image above its size limit (e.g.
        // Anthropic's 3000 px once a request has many images). Fit it here so
        // an old attachment cannot 400 every later turn.
        if (auto fitted =
                fit_image_to_provider_limits(ip->data, ip->mime_type)) {
          ip->data = std::move(fitted->data);
          ip->mime_type = std::move(fitted->mime_type);
        }
      }
      kept.push_back(std::move(part));
    }

    if (!kept.empty()) {
      result.emplace_back(msg.role, std::move(kept));
    }
  }

  return close_unpaired_tool_calls(std::move(result));
}

Messages close_unpaired_tool_calls(Messages messages) {
  // Ids only: get_tool_results()/get_tool_calls() would copy every payload.
  std::unordered_set<std::string> result_ids;
  for (const auto& msg : messages) {
    for (const auto& part : msg.content) {
      if (const auto* tr = std::get_if<ToolResultContentPart>(&part);
          tr && !tr->tool_call_id.empty()) {
        result_ids.insert(tr->tool_call_id);
      }
    }
  }

  Messages out;
  out.reserve(messages.size() + 4);
  std::size_t closed = 0;
  for (auto& msg : messages) {
    std::vector<ToolResultContentPart> missing;
    for (const auto& part : msg.content) {
      const auto* call = std::get_if<ToolCallContentPart>(&part);
      if (!call || call->id.empty() || result_ids.contains(call->id)) continue;
      missing.emplace_back(
          call->id,
          JsonValue{{"error",
                     "Tool call interrupted before a result was recorded."}},
          true);
      result_ids.insert(call->id);
    }
    out.push_back(std::move(msg));
    if (missing.empty()) continue;
    closed += missing.size();
    out.push_back(Message::tool_results(missing));
  }

  if (closed > 0) {
    LOG_WARN(
        "close_unpaired_tool_calls: synthesized {} tool result(s) for "
        "interrupted function calls",
        closed);
  }
  return out;
}

bool has_tool_result_images(const Messages& messages) {
  return std::any_of(messages.begin(), messages.end(), [](const Message& msg) {
    return std::any_of(
        msg.content.begin(), msg.content.end(), [](const ContentPart& part) {
          const auto* tr = std::get_if<ToolResultContentPart>(&part);
          return tr && ImageTool::is_image_result(*tr);
        });
  });
}

Messages lift_tool_result_images(Messages messages) {
  if (!has_tool_result_images(messages)) return messages;
  Messages out;
  out.reserve(messages.size() + 1);
  MessageContent images;  // pixels from the current run of tool results
  // Payloads already sent in this request. Reloading the same screenshot
  // (a re-read path, a retry, two turns of "look again") otherwise re-uploads
  // the same megabytes on every later turn, since history is resent whole.
  std::unordered_set<uint64_t> sent_payloads;
  const auto flush = [&] {
    if (images.empty()) return;
    out.emplace_back(kMessageRoleUser, std::move(images));
    images.clear();
  };

  for (auto& msg : messages) {
    if (!msg.has_tool_results()) flush();
    for (auto& part : msg.content) {
      auto* tr = std::get_if<ToolResultContentPart>(&part);
      if (!tr || !ImageTool::is_image_result(*tr)) continue;
      auto& result = tr->result;
      // A result holds one image (the flat shape) or a batch of them.
      const std::vector<JsonValue*> entries =
          ImageTool::mutable_entries(result);
      const bool single = entries.size() == 1;
      size_t sent = 0;
      size_t repeated = 0;
      size_t unsupported = 0;
      for (JsonValue* entry : entries) {
        std::string mime = (*entry)["mime_type"].get<std::string>();
        if (!ImageTool::is_supported_mime_type(mime)) {
          // Written by an older image tool; providers reject this format.
          ++unsupported;
          continue;
        }
        std::string& payload = (*entry)["data"].get_ref<std::string&>();
        // Fit before hashing so identical images dedupe after fitting, and so
        // a stored payload above a provider's limit cannot fail every turn
        // that resends it.
        if (auto fitted = fit_image_to_provider_limits(payload, mime)) {
          payload = std::move(fitted->data);
          mime = std::move(fitted->mime_type);
          (*entry)["mime_type"] = mime;
          (*entry)["width"] = fitted->width;
          (*entry)["height"] = fitted->height;
          (*entry)["size_bytes"] =
              static_cast<long long>(payload.size() / 4 * 3);
        }
        // Hash rather than keep the base64: the set would otherwise hold
        // megabytes that the lifted copy already owns. The mime is folded in
        // so the same bytes under two types cannot collapse into one.
        const uint64_t key = fnv1a64_cont(fnv1a64(mime), payload);
        if (sent_payloads.insert(key).second) {
          images.emplace_back(ImageContentPart{
              std::move(payload), std::move(mime),
              entry->value("path", std::string())});
          ++sent;
        } else {
          // The model keeps the text result, so it still knows the file was
          // read and that the pixels it is being asked about are above.
          ++repeated;
        }
      }
      // Built after fitting so the dimensions and byte count it reports are
      // the ones actually being sent.
      std::string text = ImageTool::summary(result);
      // The single-image wording is what the model has always been told, and
      // the tests pin it; a batch gets a count instead.
      if (sent == 1 && repeated == 0 && unsupported == 0 && single) {
        text += "; the image follows.";
      } else if (sent == 0 && repeated == 0 && unsupported == 1 && single) {
        // The one image this result holds cannot be shown at all.
        text += "; this format cannot be shown, convert it to png and load "
                "that instead.";
      } else {
        if (sent > 0) {
          text += "; " + std::to_string(sent) +
                  (sent == 1 ? " image follows" : " images follow");
          text += ".";
        }
        if (repeated > 0) {
          text += " " + std::to_string(repeated) +
                  " byte-identical to an image already sent in this "
                  "conversation, so not repeated.";
        }
        if (unsupported > 0) {
          text += " " + std::to_string(unsupported) +
                  " in a format providers reject; convert to png and load "
                  "that instead.";
        }
      }
      result = std::move(text);
    }
    out.push_back(std::move(msg));
  }
  flush();
  return out;
}

std::size_t count_request_images(const Messages& messages) {
  std::size_t count = 0;
  for (const auto& msg : messages) {
    count += static_cast<std::size_t>(std::count_if(
        msg.content.begin(), msg.content.end(), [](const ContentPart& part) {
          return std::holds_alternative<ImageContentPart>(part);
        }));
  }
  return count;
}

bool has_excess_images(const Messages& messages, std::size_t max_images) {
  std::size_t count = 0;
  std::size_t bytes = 0;
  for (const auto& msg : messages) {
    for (const auto& part : msg.content) {
      if (const auto* image = std::get_if<ImageContentPart>(&part)) {
        ++count;
        bytes += image->data.size();
      }
    }
  }
  return count > max_images || bytes > kMaxRequestImageBytes;
}

Messages cap_request_images(Messages messages, std::size_t max_images) {
  // Newest images live at the end of the history. Keep them first: walk the
  // images backwards and stop before either the count cap or the byte budget
  // would be exceeded.
  std::vector<ImageContentPart*> images;
  std::size_t total_bytes = 0;
  for (auto& msg : messages) {
    for (auto& part : msg.content) {
      if (auto* image = std::get_if<ImageContentPart>(&part)) {
        images.push_back(image);
        total_bytes += image->data.size();
      }
    }
  }
  if (images.size() <= max_images && total_bytes <= kMaxRequestImageBytes) {
    return messages;
  }

  std::size_t keep = 0;
  std::size_t kept_bytes = 0;
  for (std::size_t i = images.size(); i-- > 0;) {
    if (keep >= max_images) break;
    const std::size_t size = images[i]->data.size();
    // Always keep the newest image: dropping it would hide the very attachment
    // the current turn is about. Everything older yields to the budget.
    if (keep > 0 && kept_bytes + size > kMaxRequestImageBytes) break;
    kept_bytes += size;
    ++keep;
  }
  if (keep >= images.size()) return messages;

  std::size_t to_drop = images.size() - keep;
  for (auto& msg : messages) {
    if (to_drop == 0) break;
    for (auto& part : msg.content) {
      auto* image = std::get_if<ImageContentPart>(&part);
      if (!image) continue;
      const std::string what =
          image->description.empty() ? "image" : image->description;
      part = TextContentPart{
          "[Earlier image omitted to stay within provider limits: " + what +
          ". Load it again with the image tool if it is still needed.]"};
      if (--to_drop == 0) break;
    }
  }
  return messages;
}

// ── Provider options ──

JsonValue build_options(const Model& model,
                        const std::optional<std::string>& reasoning_effort,
                        std::optional<int> budget_tokens) {
  JsonValue opts = JsonValue::object();

  // Reasoning effort
  if (reasoning_effort.has_value()) {
    opts["reasoning_effort"] = *reasoning_effort;
  }

  // Budget tokens for reasoning models
  if (budget_tokens.has_value()) {
    opts["budget_tokens"] = *budget_tokens;
  }

  // Model-specific options
  const std::string id = to_lower(model.name);

  // Anthropic extended thinking
  if (contains(id, "claude") && budget_tokens.has_value()) {
    opts["thinking"] = {{"type", "enabled"}, {"budget_tokens", *budget_tokens}};
  }

  return opts;
}

// ── Token management ──

std::optional<int> max_output_tokens(const ModelInfo& model) {
  if (model.max_tokens > 0) {
    return model.output_limit > 0 ? std::min(model.max_tokens, model.output_limit)
                                  : model.max_tokens;
  }
  if (model.output_limit > 0) return model.output_limit;
  return std::nullopt;
}

// ── Schema normalization ──

JsonValue normalize_schema(const JsonValue& schema, const Model& model) {
  JsonValue result = schema;
  const std::string id = to_lower(model.name);
  const std::string provider = to_lower(model.provider);

  // Providers that reject top-level anyOf/oneOf (Anthropic, Bedrock, etc.)
  bool rejects_top_level_keywords =
      provider == "anthropic" || provider == "bedrock" || contains(id, "claude") ||
      contains(id, "amazon") || contains(id, "bedrock");

  // Flatten anyOf/oneOf for strict providers
  if (rejects_top_level_keywords) {
    if (result.contains("anyOf") || result.contains("oneOf") || result.contains("allOf")) {
      result.erase("anyOf");
      result.erase("oneOf");
      result.erase("allOf");
      result.erase("enum");
      result.erase("not");
      result["type"] = "object";
      if (!result.contains("properties")) {
        result["properties"] = JsonValue::object();
      }
    }
  }

  // LLM tool APIs (Gemini protobuf, OpenAI/Zen Responses, many OpenAI-
  // compatible proxies) reject JSON Schema keywords such as exclusiveMinimum.
  // Convert exclusive integer bounds to inclusive min/max and drop keys that
  // are not in the common tool-schema subset. Must run for every provider:
  // OpenAIRequestBuilder used to pass provider "openai" even for Muse Spark
  // and Gemini-via-OpenAI, so a Gemini-only strip never fired on those paths.
  std::function<void(JsonValue&)> lower = [&](JsonValue& node) {
    if (node.is_array()) {
      for (auto& item : node) {
        lower(item);
      }
      return;
    }
    if (!node.is_object()) {
      return;
    }
    auto apply_exclusive = [](JsonValue& obj, const char* exclusive_key,
                              const char* inclusive_key, int delta) {
      if (!obj.contains(exclusive_key)) {
        return;
      }
      const auto& exclusive = obj[exclusive_key];
      if (exclusive.is_number_integer()) {
        const int converted = exclusive.get<int>() + delta;
        bool replace = !obj.contains(inclusive_key) || !obj[inclusive_key].is_number();
        if (!replace) {
          const double existing = obj[inclusive_key].get<double>();
          replace = delta > 0 ? existing < converted : existing > converted;
        }
        if (replace) {
          obj[inclusive_key] = converted;
        }
      }
      obj.erase(exclusive_key);
    };
    apply_exclusive(node, "exclusiveMinimum", "minimum", 1);
    apply_exclusive(node, "exclusiveMaximum", "maximum", -1);

    static const char* kDrop[] = {
        "$schema", "$id", "$comment", "if", "then", "else",
        "unevaluatedProperties", "prefixItems", "readOnly", "writeOnly"};
    for (const char* key : kDrop) {
      node.erase(key);
    }
    if (node.contains("type") && node["type"].is_null()) {
      node.erase("type");
    }
    for (auto it = node.begin(); it != node.end(); ++it) {
      lower(*it);
    }
  };
  lower(result);

  return result;
}

// ── Utility ──

bool is_opus_family(std::string_view model_id) {
  const std::string id = to_lower(model_id);
  return id.find("opus-4-6") != std::string::npos ||
         id.find("opus-4.6") != std::string::npos ||
         id == "opus" ||
         id.ends_with("/opus");
}

}  // namespace ProviderTransform
}  // namespace qcode
