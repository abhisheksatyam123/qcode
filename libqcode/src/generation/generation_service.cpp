#include <qcode/generation/turn_prefix.h>
#include <qcode/session/prompt_files.h>
#include <qcode/generation/agent_mode.h>
#include <qcode/generation/model_client.h>
#include <qcode/tools/task_tool.h>
#include <qcode/compaction/compaction_request.h>
#include <qcode/generation/call_usage.h>
#include <qcode/generation/generation_service.h>
#include <qcode/session/task_notes.h>
#include <qcode/session/instructions.h>
#include <qcode/session/environment_info.h>
#include <qcode/core/perf.h>
#include <qcode/generation/generation_continue.h>
#include <qcode/config/config.h>
#include <qcode/session/token_budget.h>
#include <qcode/tools/tool_catalog.h>
#include <qcode/tools/task_target.h>
#include <qcode/tools/tool_executor.h>
#include <qcode/tools/multi_step_coordinator.h>
#include <qcode/session/session_store.h>
#include <qcode/core/event.h>
#include <qcode/core/errors.h>
#include "generation/stream_step.h"

#include <algorithm>
#include <regex>
#include <atomic>
#include <random>
#include <chrono>
#include <cstdlib>
#include <ctime>
#include <functional>
#include <future>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <utility>

#include <qcode/core/client.h>
#include <qcode/core/logger.h>
#include <qcode/providers/openai.h>
#include <qcode/providers/provider_profile.h>
#include <qcode/transform/provider_transform.h>
#include <qcode/providers/registry.h>
#include <qcode/providers/authenticated_providers.h>
#include <nlohmann/json.hpp>

namespace qcode {

using namespace contract;

static bool looks_like_auth_error(const std::string& message) {
  // Zen returns ModelError / content-policy failures as HTTP 401. Those are
  // request-shape problems, not expired credentials.
  if (message.find("ModelError") != std::string::npos ||
      message.find("is not supported") != std::string::npos ||
      message.find("content_filter") != std::string::npos) {
    return false;
  }
  return message.find("401") != std::string::npos ||
         message.find("authentication") != std::string::npos ||
         message.find("unauthenticated") != std::string::npos ||
         message.find("invalid_grant") != std::string::npos ||
         message.find("access token") != std::string::npos;
}

// Fingerprint of one tool step: the calls AND their results, so "same call,
// new output" is not treated as a stuck loop (e.g. re-read after edit,
// poll/retry bash). Hashes the JSON in place instead of dumping every tool
// output to a string (and keeping it) each step.
static size_t tool_step_fingerprint(const std::vector<qcode::ToolCall>& calls,
                                    const std::vector<qcode::ToolResult>& results) {
  size_t h = 0;
  const auto mix = [&h](size_t v) {
    h ^= v + 0x9e3779b9u + (h << 6) + (h >> 2);
  };
  const std::hash<std::string> str_hash;
  const std::hash<nlohmann::json> json_hash;
  for (const auto& call : calls) {
    mix(str_hash(call.tool_name));
    mix(json_hash(call.arguments));
  }
  mix(calls.size());
  for (const auto& res : results) {
    mix(str_hash(res.tool_name));
    mix(res.is_success() ? 1 : 2);
    mix(json_hash(res.result));
    if (res.error) mix(str_hash(*res.error));
  }
  return h;
}


// Parent + workspace for a session, used to stamp the Zen cache-affinity and
// project headers the same way the lead turn does.
struct SessionContext {
  std::string parent_session_id;
  std::string workspace;
};

SessionContext session_context(const std::string& session_id) {
  SessionContext out;
  if (session_id.empty()) return out;
  if (const auto info = qcode::session::get_session_info(session_id)) {
    out.parent_session_id = info->parent_session_id;
    out.workspace = info->workspace;
  }
  return out;
}

// Client + wire model id for one catalog model, with the provider's
// credentials (OAuth tokens, env keys) filled in like a lead turn.
ResolvedModelClient resolve_model_client(const ProviderInfo& provider,
                                         const ModelInfo* model_info,
                                         const std::string& model_id,
                                         const std::string& session_id) {
  const ProviderInfo* target_provider = &provider;
  const ModelInfo* target_model_info = model_info;
  const std::string& target_model_id = model_id;
  ResolvedModelClient out;
    qcode::providers::ProviderOptions prov_opts;
    prov_opts.base_url = target_provider->api_url;
    prov_opts.api_key = target_provider->api_key;
    prov_opts.headers = target_provider->headers;
    prov_opts.protocol = (target_model_info && !target_model_info->protocol.empty())
                             ? target_model_info->protocol
                             : target_provider->protocol;
    prov_opts.project_id = target_provider->project_id;

    qcode::providers::register_authenticated_providers();
    if (target_provider->id == "cursor") {
      if (prov_opts.api_key.empty()) {
        prov_opts.api_key = get_cursor_access_token();
      }
    } else if (target_provider->id.find("antigravity") != std::string::npos ||
               target_provider->name.find("Antigravity") != std::string::npos) {
      const auto fresh = get_antigravity_token(/*force_refresh=*/false);
      if (!fresh.empty()) {
        prov_opts.api_key = fresh;
      }
    } else if (target_provider->id == "openrouter") {
      if (prov_opts.api_key.empty()) {
        const char* key = std::getenv("OPENROUTER_API_KEY");
        if (key && *key) prov_opts.api_key = key;
      }
    } else if (target_provider->id == "anthropic" ||
               target_provider->name.find("Anthropic") != std::string::npos) {
      if (prov_opts.api_key.empty() || prov_opts.api_key.starts_with("sk-ant-oat")) {
        const auto fresh = get_anthropic_token(/*force_refresh=*/false);
        if (!fresh.empty()) prov_opts.api_key = fresh;
      }
    } else if (target_provider->id == "openai" ||
               target_provider->name.find("OpenAI") != std::string::npos) {
      if (prov_opts.api_key.empty()) {
        const char* key = std::getenv("OPENAI_API_KEY");
        if (key && *key) prov_opts.api_key = key;
      }
    }

    const auto session_ctx = session_context(session_id);
    const auto call = prepare_provider_call(
        prov_opts, target_provider->id, target_model_id, session_id,
        session_ctx.parent_session_id, session_ctx.workspace);
    out.wire_model = call.wire_model_id.empty() ? target_model_id : call.wire_model_id;

    auto resolution = qcode::providers::ProviderRegistry::instance().resolve(
        target_provider->id, prov_opts);
    if (!resolution.ok()) {
      out.error = "Failed to resolve client for provider '" + target_provider->id +
                  "': " + resolution.error;
      return out;
    }
    out.client = std::move(resolution.client);
    return out;
}




std::optional<FallbackTarget> select_fallback_candidate(
    const std::vector<ProviderInfo>& providers,
    const std::string& current_provider_id,
    const std::string& current_model_id,
    const std::set<std::string>& excluded_keys) {
  // opencode-go is a prepaid subscription: calls have no marginal cost, so a
  // failover must not silently switch to a metered provider.
  const bool current_is_free = (current_provider_id == "opencode" ||
                                current_provider_id == "opencode-go" ||
                                current_provider_id == "opencode_go" ||
                                current_model_id.find(":free") != std::string::npos ||
                                current_model_id.find("-free") != std::string::npos ||
                                current_provider_id == "antigravity");

  struct ScoredCandidate {
    const ProviderInfo* provider = nullptr;
    const ModelInfo* model = nullptr;
    double score = 0.0;
  };
  std::vector<ScoredCandidate> scored;

  auto evaluate_catalog = [&](bool require_working) {
    scored.clear();
    for (const auto& prov : providers) {
      if (!is_provider_authenticated(prov)) continue;
      for (const auto& mod : prov.models) {
        if (require_working && !is_model_working(prov, mod)) continue;
        const std::string key = prov.id + ":" + mod.id;
        if (excluded_keys.count(key) || (prov.id == current_provider_id && mod.id == current_model_id)) {
          continue;
        }
        const bool m_is_free = (mod.input_cost == 0.0 && mod.output_cost == 0.0) ||
                               prov.id == "opencode" ||
                               prov.id == "opencode-go" ||
                               prov.id == "opencode_go" ||
                               mod.id.find(":free") != std::string::npos ||
                               mod.id.find("-free") != std::string::npos ||
                               prov.id == "antigravity";

        // If current model is free, never silently bill the user with a paid model
        double score = 100.0;
        if (current_is_free) {
          if (!m_is_free) continue;
          score += 50.0;
        } else {
          if (!m_is_free) score += 30.0;
        }

        // Different provider bonus to escape vendor-wide outages/rate-limits
        if (prov.id != current_provider_id) {
          score += 20.0;
        }

        // Factor in historical runtime telemetry
        const auto perf = qcode::session::get_model_performance_summary(mod.id, prov.id);
        if (perf.total_turns > 0) {
          score += (perf.success_rate() * 0.2);
          if (perf.failed_turns > 0) {
            score -= (perf.failed_turns * 5.0);
          }
        }

        if (mod.reasoning) score += 5.0;

        scored.push_back({&prov, &mod, score});
      }
    }
  };

  evaluate_catalog(true);
  if (scored.empty()) {
    evaluate_catalog(false);
  }

  if (scored.empty()) return std::nullopt;

  std::sort(scored.begin(), scored.end(),
            [](const ScoredCandidate& a, const ScoredCandidate& b) {
              return a.score > b.score;
            });

  FallbackTarget target;
  target.provider = scored.front().provider;
  target.model_info = scored.front().model;
  target.model_id = scored.front().model->id;
  return target;
}

// ──────────────────────────────────────────────────────────────
//  Multi-agent: subagent turn
// ──────────────────────────────────────────────────────────────

// Who a subagent inherits from: the caller's model is the default model of a
// task, so the runner a subagent gets defaults to the subagent's own model.
static SubagentRunner make_subagent_runner(SubagentEnv env);

// opencode.json catalog entry for provider/model (id or display name).
static const ModelInfo* find_catalog_model(const std::vector<ProviderInfo>& providers,
                                           const std::string& provider_id,
                                           const std::string& model_id) {
  for (const auto& p : providers) {
    if (p.id != provider_id && p.name != provider_id) continue;
    for (const auto& m : p.models) {
      if (m.id == model_id || m.name == model_id) return &m;
    }
  }
  return nullptr;
}

std::string subagent_system_prompt(const SubagentEnv& env, const std::string& task_id,
                                   const std::string& provider_id,
                                   const std::string& model_id,
                                   const std::string& description, bool vision) {
  // Intro + bullets: libqcode/prompts/subagent.md (or its override). The
  // built-in template is static; placeholders are still expanded so overrides
  // that use them anywhere keep working. The description line expands to
  // "Task: <description>\n" or nothing.
  const std::string description_line =
      description.empty() ? std::string() : "Task: " + description + "\n";
  std::string s = qcode::expand_prompt_placeholders(
      qcode::load_prompt("subagent").text,
      {{"task_id", task_id},
       {"provider", provider_id},
       {"model", model_id},
       {"description_line", description_line}});
  s += "\n";  // the loader strips the file's final newline
  // Layout-aware: a task folder bullet for the per-task layout, the legacy
  // single-file wording otherwise. Shared by siblings (same workspace), so it
  // belongs to the cacheable prefix.
  s += qcode::task_notes::subagent_task_bullet(
      qcode::task_notes::resolve(env.workspace));
  s += "\n" + subagent_rules_block();
  s += "\n" + ToolCatalog::build_tool_section(ToolConfig::subagent(vision));
  s += "\n" + format_provider_catalog_for_prompt(*env.providers, provider_id, model_id);
  const std::string instructions =
      format_instructions_section(load_instructions(env.workspace));
  if (!instructions.empty()) s += "\n" + instructions;
  const std::string env_block = qcode::environment_block(env.workspace);
  if (!env_block.empty()) s += "\n" + env_block;
  // Prompt-cache tail: the per-subagent identity comes LAST, after the shared
  // rules and the environment block. Providers cache an implicit prefix up to
  // the first differing token, so anything here may differ between siblings
  // (task_id/description are unique, provider:model differs when siblings run
  // on different models) without invalidating the ~3k-token prefix above.
  s += "\n\n### This subagent\n";
  s += "- task_id: " + task_id + "\n";
  s += "- model: " + provider_id + ":" + model_id + "\n";
  if (!description.empty()) s += "- task: " + description + "\n";
  return s;
}

// One subagent turn on one model: the one named in args["model"], else the
// caller's. No fallback: an error goes back to the caller, which decides.
static JsonValue run_subagent_turn(const SubagentEnv& env,
                                   std::shared_ptr<std::atomic<bool>> abort_flag,
                                   const JsonValue& args) {
  const std::string prompt_text = args.value("prompt", "");
  if (prompt_text.empty()) return JsonValue{{"error", "task prompt is required"}};
  if (!abort_flag) abort_flag = std::make_shared<std::atomic<bool>>(false);
  if (abort_flag->load()) return JsonValue{{"error", "Subagent cancelled due to abort flag"}};
  if (!env.providers) return JsonValue{{"error", "No AI provider configured for subagents"}};
  const std::string description = args.value("description", "");
  const std::string sub_session_id = args.value("session_id", "");

  const std::string requested_model_arg = args.value("model", "");
  std::string fallback_from;
  std::string fallback_reason;
  SubagentTarget target = resolve_subagent_target(
      requested_model_arg, *env.providers, env.provider_id, env.model_id);
  if (!target.provider && !env.model_id.empty() && requested_model_arg != env.model_id) {
    LOG_WARN("run_subagent_turn: requested model '{}' not found, falling back to lead model '{}:{}'",
             requested_model_arg, env.provider_id, env.model_id);
    fallback_from = requested_model_arg;
    fallback_reason = target.error.empty() ? "model not found" : target.error;
    target = resolve_subagent_target(
        env.model_id, *env.providers, env.provider_id, env.model_id);
  }
  if (!target.provider) {
    return JsonValue{{"error", target.error.empty() ? "No provider for the subagent"
                                                    : target.error}};
  }
  const ProviderInfo* target_provider = target.provider;
  const ModelInfo* target_model_info = target.model_info;
  std::string target_model_id = target.model_id;

  try {
    ResolvedModelClient resolved =
        resolve_model_client(*target_provider, target_model_info, target_model_id, "");
    if (!resolved.ok() && !env.model_id.empty() && target_model_id != env.model_id) {
      LOG_WARN("run_subagent_turn: client resolution failed for '{}' ({}), falling back to lead model '{}:{}'",
               target_model_id, resolved.error, env.provider_id, env.model_id);
      if (fallback_from.empty()) {
        fallback_from = target_provider->id + ":" + target_model_id;
        fallback_reason = resolved.error;
      }
      const SubagentTarget fallback_target = resolve_subagent_target(
          env.model_id, *env.providers, env.provider_id, env.model_id);
      if (fallback_target.provider) {
        target_provider = fallback_target.provider;
        target_model_info = fallback_target.model_info;
        target_model_id = fallback_target.model_id;
        resolved = resolve_model_client(*target_provider, target_model_info, target_model_id, "");
      }
    }
    if (!resolved.ok()) return JsonValue{{"error", resolved.error}};
    qcode::Client subagent_client = std::move(resolved.client);

    // Route this thread's logs to the child's own session file for the
    // duration of the subagent turn (restored when the scope exits).
    std::optional<qcode::logger::ScopedThreadSession> child_bind;
    if (!sub_session_id.empty()) {
      child_bind.emplace(sub_session_id);
      qcode::session::set_session_provider_model(sub_session_id, target_provider->id,
                                                 target_model_id);
    }

    const bool vision = target_model_info != nullptr && target_model_info->vision;
    int max_steps = 0;
    if (const char* env_steps = std::getenv("QCODE_MAX_STEPS")) {
      try {
        const int v = std::stoi(env_steps);
        if (v >= 0) max_steps = v;
      } catch (...) {}
    }
    qcode::GenerateOptions sub_opts(
        resolved.wire_model,
        subagent_system_prompt(env, sub_session_id, target_provider->id, target_model_id,
                               description, vision),
        "");
    // Same bounded output budget as the lead: opencode.json max_tokens capped
    // by limit.output (an unset budget lets OpenRouter pick 131072 and fail
    // with 402). A model missing from the catalog inherits the caller's.
    const ModelInfo* budget_model =
        target_model_info != nullptr
            ? target_model_info
            : find_catalog_model(*env.providers, env.provider_id, env.model_id);
    if (budget_model != nullptr) {
      sub_opts.max_tokens = ProviderTransform::max_output_tokens(*budget_model);
    }
    apply_variant_options(sub_opts, target_model_info, "", target_model_id);
    sub_opts.tools = ToolCatalog::build_definitions(ToolConfig::subagent(vision));
    sub_opts.max_steps = max_steps;
    sub_opts.workspace = env.workspace;
    sub_opts.abort_flag = abort_flag;
    sub_opts.session_id = sub_session_id;
    sub_opts.subagent_runner = make_subagent_runner(
        {env.providers, target_provider->id, target_model_id, env.workspace});
    if (args.value("resume", false) && !sub_session_id.empty()) {
      // Resumed task: its own conversation so far (from the latest summary
      // on), which already ends with the new prompt (TaskTool saved it).
      sub_opts.messages = prepare_turn_history(
          qcode::session::load_session_history_parsed(sub_session_id),
          /*drop_system_notes=*/true);
      if (sub_opts.messages.empty() || sub_opts.messages.back().role != kMessageRoleUser) {
        sub_opts.messages.push_back(Message::user(prompt_text));
      }
    } else {
      sub_opts.messages.push_back(Message::user(prompt_text));
    }

    if (!sub_session_id.empty()) {
      sub_opts.on_tool_call_start = [sub_session_id](const ToolCall& call) {
        nlohmann::json call_json = {
            {"id", call.id},
            {"name", call.tool_name},
            {"arguments", call.arguments},
        };
        qcode::session::save_message(sub_session_id, "ToolCall", call_json.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace));
      };
      sub_opts.on_tool_call_finish = [sub_session_id](const ToolResult& res) {
        nlohmann::json result_json = {
            {"tool_call_id", res.tool_call_id},
            {"tool_name", res.tool_name},
            {"result", res.result},
            {"is_error", !res.is_success()},
            {"duration_ms", 0},
        };
        qcode::session::save_message(sub_session_id, "ToolResult", result_json.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace));
      };
    }

    qcode::GenerateResult res = MultiStepCoordinator::execute_multi_step(
        sub_opts, [&subagent_client, &sub_session_id, target_provider,
                   target_model_info](const GenerateOptions& step_opts) {
          const qcode::perf::Stopwatch watch;
          qcode::GenerateResult step_res = subagent_client.generate_text(step_opts);
          if (!sub_session_id.empty()) {
            // The child session keeps its own Stats, each call priced at its
            // model's opencode.json rates (the lead session is not charged).
            record_model_call(nullptr, sub_session_id, target_model_info,
                              model_call_usage(step_opts, step_res,
                                               target_provider->id,
                                               target_model_info, watch.ms()),
                              0, false, step_res.is_success());
          }
          return step_res;
        },
        MultiStepCoordinator::AutoCompact{
            .threshold = compaction::auto_compact_threshold(budget_model),
            .on_compacted =
                [&sub_session_id](const std::string& message) {
                  // The child session's history continues from the summary.
                  if (!sub_session_id.empty()) {
                    qcode::session::save_message(sub_session_id, "User", message);
                  }
                }});

    if (abort_flag->load()) return JsonValue{{"error", "Subagent cancelled due to abort flag"}};
    if (!res.is_success()) {
      if (!env.model_id.empty() && target_model_id != env.model_id && !abort_flag->load()) {
        LOG_WARN("run_subagent_turn: subagent failed on '{}' ({}), retrying on lead model '{}:{}'",
                 target_model_id, res.error_message(), env.provider_id, env.model_id);
        if (fallback_from.empty()) {
          fallback_from = target_provider->id + ":" + target_model_id;
          fallback_reason = res.error_message();
        }
        const SubagentTarget fallback_target = resolve_subagent_target(
            env.model_id, *env.providers, env.provider_id, env.model_id);
        if (fallback_target.provider) {
          ResolvedModelClient fallback_res = resolve_model_client(
              *fallback_target.provider, fallback_target.model_info, fallback_target.model_id, "");
          if (fallback_res.ok()) {
            qcode::Client lead_client = std::move(fallback_res.client);
            auto lead_generate = [&lead_client](GenerateOptions step_opts) {
              step_opts.max_steps = 1;
              return lead_client.generate_text(step_opts);
            };
            res = MultiStepCoordinator::execute_multi_step(
                sub_opts, lead_generate,
                MultiStepCoordinator::AutoCompact{
                    .threshold = compaction::auto_compact_threshold(fallback_target.model_info),
                    .on_compacted =
                        [&sub_session_id](const std::string& message) {
                          if (!sub_session_id.empty()) {
                            qcode::session::save_message(sub_session_id, "User", message);
                          }
                        }});
            target_provider = fallback_target.provider;
            target_model_id = fallback_target.model_id;
          }
        }
      }

      // If still not successful and env.providers is present, pick the best rated fallback candidate
      if (!res.is_success() && env.providers && !abort_flag->load()) {
        std::set<std::string> tried = {target_provider->id + ":" + target_model_id};
        if (!env.model_id.empty()) tried.insert(env.provider_id + ":" + env.model_id);
        if (auto fallback = select_fallback_candidate(*env.providers, target_provider->id, target_model_id, tried)) {
          ResolvedModelClient fallback_res = resolve_model_client(
              *fallback->provider, fallback->model_info, fallback->model_id, sub_session_id);
          if (fallback_res.ok()) {
            LOG_WARN("run_subagent_turn: subagent failed on '{}:{}' ({}), retrying on fallback model '{}:{}'",
                     target_provider->id, target_model_id, res.error_message(),
                     fallback->provider->id, fallback->model_id);
            if (fallback_from.empty()) {
              fallback_from = target_provider->id + ":" + target_model_id;
              fallback_reason = res.error_message();
            }
            qcode::Client fallback_client = std::move(fallback_res.client);
            auto fallback_generate = [&fallback_client](GenerateOptions step_opts) {
              step_opts.max_steps = 1;
              return fallback_client.generate_text(step_opts);
            };
            res = MultiStepCoordinator::execute_multi_step(
                sub_opts, fallback_generate,
                MultiStepCoordinator::AutoCompact{
                    .threshold = compaction::auto_compact_threshold(fallback->model_info),
                    .on_compacted =
                        [&sub_session_id](const std::string& message) {
                          if (!sub_session_id.empty()) {
                            qcode::session::save_message(sub_session_id, "User", message);
                          }
                        }});
            target_provider = fallback->provider;
            target_model_id = fallback->model_id;
          }
        }
      }
    }
    if (!res.is_success()) {
      return JsonValue{{"error", !res.error_message().empty() ? res.error_message()
                                                              : "subagent generation failed"}};
    }
    if (res.text.find_first_not_of(" \t\r\n") == std::string::npos) {
      return JsonValue{{"error", "empty output"}};
    }
    if (qcode::task_notes::resolve(env.workspace).exists) {
      const std::string label = !description.empty() ? description : prompt_text;
      qcode::task_notes::append_log(env.workspace, "sub",
                                    "done (" + target_provider->id + ":" + target_model_id +
                                        "): " + label.substr(0, 120));
    }
    std::string output_text = res.text;
    const std::string used_model_full = target_provider->id + ":" + target_model_id;
    const std::string fallback_error =
        fallback_reason.empty() ? "unknown error" : fallback_reason;
    if (!fallback_from.empty()) {
      output_text = "[model fallback: requested " + fallback_from + " failed (" +
                    fallback_error + "); ran on " + used_model_full + "]\n\n" + output_text;
    }
    JsonValue out{{"output", output_text},
                  {"provider", target_provider->id},
                  {"model", target_model_id}};
    if (!fallback_from.empty()) {
      out["fallback"] = JsonValue{{"requested", fallback_from},
                                  {"error", fallback_error},
                                  {"used", used_model_full}};
    }
    return out;
  } catch (const std::exception& e) {
    return JsonValue{{"error", std::string("subagent crashed: ") + e.what()}};
  }
}

static SubagentRunner make_subagent_runner(SubagentEnv env) {
  return [env = std::move(env)](const JsonValue& args,
                                std::shared_ptr<std::atomic<bool>> abort_flag) {
    return run_subagent_turn(env, std::move(abort_flag), args);
  };
}

// ──────────────────────────────────────────────────────────────
//  Tools-enabled generation path (bus version)
// ──────────────────────────────────────────────────────────────
static void run_tools_generation_bus(
    qcode::Client& client,
    qcode::GenerateOptions gen_options,
    bus::BusPort& bus,
    GenerationContext& ctx,
    const std::function<bool(qcode::Client&)>& refresh_client = nullptr,
    std::string provider_id = "",
    const ModelInfo* model_info = nullptr,
    const std::vector<ProviderInfo>* providers = nullptr) {
  // One request serves every step. A StreamOptions is a GenerateOptions, so
  // streamed steps pass it to stream_text() without copying the history.
  qcode::StreamOptions request(std::move(gen_options));
  qcode::GenerateOptions& options = request;
  std::set<std::string> tried_models = {provider_id + ":" + options.model};
  // Steps stream (text shows as the model writes it) when the client can;
  // QCODE_TOOL_STREAMING=0 keeps one blocking generate_text() per step.
  const char* tool_streaming_env = std::getenv("QCODE_TOOL_STREAMING");
  const bool tool_streaming =
      !(tool_streaming_env && std::string_view(tool_streaming_env) == "0");

  struct InFlightTool {
    std::chrono::steady_clock::time_point started;
    std::string tool_name;
  };
  auto tool_starts = std::make_shared<std::map<std::string, InFlightTool>>();
  auto callback_mutex    = std::make_shared<std::mutex>();
  auto step_counter      = std::make_shared<std::atomic<int>>(0);
  const int max_steps    = options.max_steps;

  // ── Tool call started: emit ToolCallStarted ──
  options.on_tool_call_start =
      [&bus, &ctx, tool_starts, step_counter, max_steps,
       callback_mutex](const qcode::ToolCall& call) {
        std::lock_guard<std::mutex> lock(*callback_mutex);
        // Announced already (the step announces its calls before running).
        if (tool_starts->contains(call.id)) return;
        LOG_DEBUG("generation_service: on_tool_call_start tool={} step={}/{}", call.tool_name, (int)*step_counter, max_steps);
        auto now = std::chrono::steady_clock::now();
        (*tool_starts)[call.id] = InFlightTool{now, call.tool_name};
        (*step_counter)++;

        bus.publish<ToolCallStarted>({
            .session_id = ctx.session_id,
            .tool_call_id = call.id,
            .tool_name = call.tool_name,
            .arguments = call.arguments
        });
      };

  // ── Tool call finished: emit ToolCallCompleted ──
  options.on_tool_call_finish =
      [&bus, &ctx, tool_starts,
       callback_mutex](const qcode::ToolResult& res) {
        std::lock_guard<std::mutex> lock(*callback_mutex);
        double duration_s = 0.0;
        auto start_it = tool_starts->find(res.tool_call_id);
        if (start_it != tool_starts->end()) {
          duration_s = std::chrono::duration<double>(
              std::chrono::steady_clock::now() - start_it->second.started).count();
          tool_starts->erase(start_it);
          LOG_DEBUG("generation_service: on_tool_call_finish tool={} success={} duration={:.1f}s", res.tool_name, res.is_success(), duration_s);
        } else {
          LOG_DEBUG("generation_service: on_tool_call_finish tool={} success={} duration=unknown", res.tool_name, res.is_success());
        }

        ctx.tool_call_count++;
        ctx.total_tool_time_ms += duration_s * 1000.0;

        bus.publish<ToolCallCompleted>({
            .session_id = ctx.session_id,
            .tool_call_id = res.tool_call_id,
            .tool_name = res.tool_name,
            .result = res.result,
            .is_error = !res.is_success(),
            .duration_ms = duration_s * 1000.0
        });
      };

  auto flush_inflight_tools = [&bus, &ctx, tool_starts, callback_mutex](const std::string& err_msg = "Tool execution aborted") {
    std::lock_guard<std::mutex> lock(*callback_mutex);
    for (const auto& [id, info] : *tool_starts) {
      const double duration_ms =
          std::chrono::duration<double, std::milli>(
              std::chrono::steady_clock::now() - info.started)
              .count();
      bus.publish<ToolCallCompleted>({
          .session_id = ctx.session_id,
          .tool_call_id = id,
          .tool_name = info.tool_name,
          .result = {{"error", err_msg}},
          .is_error = true,
          .duration_ms = duration_ms,
      });
    }
    tool_starts->clear();
  };

  // Assistant text of each finished step goes to the UI as one MessageDelta
  // (a streamed step published it already and is only counted).
  // Only its length is kept: the text itself lives in the request history.
  size_t text_chars = 0;
  auto publish_step_text = [&bus, &ctx, &text_chars](std::string text,
                                                     bool streamed = false) {
    if (text.empty()) return;
    text_chars += text.size();
    if (streamed) return;
    bus.publish<MessageDelta>({
        .session_id = ctx.session_id,
        .text = std::move(text),
        .done = false
    });
  };

  // ── Multi-step generation loop ──
  std::optional<qcode::logger::ScopedThreadSession> turn_log_bind;
  if (!ctx.session_id.empty()) {
    turn_log_bind.emplace(ctx.session_id);
  }

  // Turn totals: usage, plus the error that ended the turn (if any).
  qcode::GenerateResult gen_result;

  // `options` is the request for every step. Each step's messages are
  // appended to its history in place, so no step re-copies the conversation
  // or its tool outputs. (The tool executor reads only tools, workspace,
  // session, abort flag and callbacks from it.)
  if (options.messages.empty() && !options.prompt.empty()) {
    options.messages.push_back(qcode::Message::user(options.prompt));
  }
  options.prompt.clear();
  options.max_steps = 1;
  options.on_retry = [&bus, &ctx](int attempt, int total_attempts,
                                  std::chrono::milliseconds delay,
                                  const std::string& err_msg) {
    double secs = delay.count() / 1000.0;
    char buf[16];
    snprintf(buf, sizeof(buf), "%.1fs", secs);
    const std::string why = format_user_facing_error(err_msg, 80);
    std::string toast_msg = "Retrying " + std::to_string(attempt) + "/" +
                            std::to_string(total_attempts) + " in " + buf;
    if (!why.empty()) toast_msg += " — " + why;
    bus.publish<contract::ErrorOccurred>({
        .session_id = ctx.session_id,
        .message = toast_msg,
        .severity = "info"
    });
  };

  // Heuristic token count of options.messages for the live context display
  // when the provider reports no prompt_tokens. Computed once on first use,
  // then grown by each appended message instead of re-walking the history.
  std::optional<size_t> est_history_tokens;
  // Context size of the next request: the last step's reported prompt
  // tokens plus estimates of the messages appended since (auto-compaction).
  size_t live_context =
      ctx.context_tokens_hint > 0
          ? ctx.context_tokens_hint
          : estimate_system_tokens(options.system) + estimate_tokens(options.messages);
  qcode::Messages scratch;  // estimate_tokens() takes a vector: move through it
  auto append_message = [&options, &est_history_tokens, &live_context,
                         &scratch](qcode::Message msg) -> size_t {
    scratch.push_back(std::move(msg));
    const size_t tokens = estimate_tokens(scratch);
    options.messages.push_back(std::move(scratch.back()));
    scratch.clear();
    if (est_history_tokens) *est_history_tokens += tokens;
    live_context += tokens;
    return tokens;
  };

  // A prompt queued while this turn runs joins the next model request instead
  // of waiting for the turn to end. Returns true when something was injected.
  auto inject_queued_prompts = [&]() -> bool {
    if (!ctx.take_queued_prompts) return false;
    auto prompts = ctx.take_queued_prompts();
    if (prompts.empty()) return false;
    std::string text;
    for (auto& p : prompts) {
      if (!text.empty()) text += "\n\n";
      text += std::move(p);
    }
    append_message(qcode::Message::user(text));
    bus.publish<UserMessageInjected>(
        {.session_id = ctx.session_id, .text = std::move(text)});
    return true;
  };

  // generate_text is a blocking HTTP POST. Without a heartbeat the TUI
  // sits on "generating" for the full read timeout and looks wedged.
  // The request is read by reference: this thread leaves `options`
  // untouched until fut.get() (and ~future joins on unwind).
  auto generate_step = [&]() {
    auto fut = std::async(std::launch::async, [&client, &options, sid = ctx.session_id]() {
      qcode::logger::ScopedThreadSession bind(sid);
      return client.generate_text(options);
    });
    int waited_sec = 0;
    while (fut.wait_for(std::chrono::seconds(15)) !=
           std::future_status::ready) {
      waited_sec += 15;
      const bool stopping =
          ctx.abort_flag && ctx.abort_flag->load();
      bus.publish<contract::ErrorOccurred>({
          .session_id = ctx.session_id,
          .message = stopping
                         ? "Stopping… waiting for the network call (" +
                               std::to_string(waited_sec) + "s)"
                         : "Still waiting for the model (" +
                               std::to_string(waited_sec) + "s)…",
          .severity = "info",
      });
    }
    return fut.get();
  };

  // ── Auto-compaction (Claude Code style) ──
  // When the next request would carry `compact_threshold` tokens or more,
  // summarize with that exact request (warm cache prefix) plus the
  // directive, then continue the turn from one continuation message.
  size_t compact_threshold = compaction::auto_compact_threshold(model_info);
  const bool is_child_turn =
      ctx.agent_mode == "subagent" ||
      (!ctx.session_id.empty() && qcode::session::is_child_session(ctx.session_id));
  int last_compact_step = -1;
  auto compact_in_loop = [&](int at_step) -> bool {
    const size_t before = live_context;
    const int messages_before = static_cast<int>(options.messages.size());
    LOG_INFO("auto-compaction: context {} >= threshold {} at step={} messages={}",
             before, compact_threshold, at_step, messages_before);
    bus.publish<contract::ErrorOccurred>({
        .session_id = ctx.session_id,
        .message = "Context at " + std::to_string(before) +
                   " tokens: compacting the conversation...",
        .severity = "info"});
    const qcode::GenerateOptions summarizer =
        compaction::build_in_loop_request(options);
    const qcode::perf::Stopwatch watch;
    qcode::GenerateResult res = compaction::run_summarizer(client, summarizer);
    record_model_call(&bus, ctx.session_id, model_info,
                      model_call_usage(summarizer, res, provider_id, model_info,
                                       watch.ms()),
                      at_step, false, res.is_success());
    LOG_INFO("Compaction summarizer (auto): model={} cached_prompt_tokens={} "
             "cache_write_tokens={} prompt_tokens={} completion_tokens={}",
             summarizer.model, res.usage.cached_prompt_tokens,
             res.usage.cache_write_tokens, res.usage.prompt_tokens,
             res.usage.completion_tokens);
    if (ctx.abort_flag && ctx.abort_flag->load()) return false;
    if (!res.is_success() || res.text.find_first_not_of(" \t\r\n") == std::string::npos) {
      const std::string err = !res.is_success() ? res.error_message()
                                                : std::string("empty summary");
      LOG_WARN("auto-compaction failed ({}); continuing uncompacted", err);
      bus.publish<contract::ErrorOccurred>({
          .session_id = ctx.session_id,
          .message = "Auto-compaction failed: " + format_user_facing_error(err, 80) +
                     " (continuing)",
          .severity = "info"});
      return false;
    }
    std::string todo_path = compaction::write_handoff(ctx.session_id, res.text);
    std::string body = compaction::continuation_message(
        res.text, todo_path, ctx.workspace, /*mid_turn=*/true);
    options.messages.clear();
    est_history_tokens.reset();
    live_context = estimate_system_tokens(options.system);
    append_message(qcode::Message::user(body));
    LOG_INFO("auto-compaction: {} -> {} tokens ({} messages -> 1), handoff {}",
             before, live_context, messages_before, todo_path);
    bus.publish<ConversationCompacted>({
        .session_id = ctx.session_id,
        .text = std::move(body),
        .todo_path = std::move(todo_path),
        .tokens_before = static_cast<int>(before),
        .tokens_after = static_cast<int>(live_context),
        .threshold = static_cast<int>(compact_threshold),
        .messages_before = messages_before,
    });
    bus.publish<ContextSizeUpdated>({.context_tokens = static_cast<int>(live_context)});
    return true;
  };

  int step = 0;
  bool finished = false;
  bool aborted = false;
  bool stuck = false;
  bool auth_retried = false;
  int auto_continues = 0;
  int step_turn_retries = 0;
  constexpr int kMaxStepTurnRetries = 3;
  // Consecutive steps with the same tool calls AND the same results.
  // Same-args retries with changing output (re-read, poll) are allowed.
  int no_progress_repeat = 0;
  std::optional<size_t> last_progress_fp;

  double turn_tools_ms = 0.0;
  double turn_model_ms = 0.0;
  auto turn_start = std::chrono::steady_clock::now();
  int turn_steps = 0;

  LOG_DEBUG("run_tools_generation_bus: starting loop max_steps={}", max_steps);
  while (!finished && (max_steps <= 0 || step < max_steps)) {
    if (ctx.abort_flag && ctx.abort_flag->load()) {
      LOG_INFO("run_tools_generation_bus: abort requested at step={}", step);
      aborted = true;
      break;
    }
    LOG_DEBUG("run_tools_generation_bus: step={} messages={}", step, options.messages.size());

    // Reports of background subagents that finished since the last request.
    if (!is_child_turn) {
      std::string notices;
      for (auto& notice : TaskTool::take_notices(ctx.session_id)) {
        if (!notices.empty()) notices += "\n\n";
        notices += std::move(notice);
      }
      if (!notices.empty()) {
        LOG_INFO("run_tools_generation_bus: injecting background task report(s) at step={}",
                 step);
        append_message(qcode::Message::user(notices));
        bus.publish<UserMessageInjected>(
            {.session_id = ctx.session_id, .text = std::move(notices)});
      }
    }

    // Compact before sending a request that reached the threshold. Not twice
    // in a row: a summary that is itself over the threshold must not loop.
    if (compact_threshold > 0 && live_context >= compact_threshold &&
        options.messages.size() > 2 &&
        (last_compact_step < 0 || step - last_compact_step >= 2)) {
      last_compact_step = step;
      if (!compact_in_loop(step)) {
        if (ctx.abort_flag && ctx.abort_flag->load()) {
          aborted = true;
          break;
        }
        LOG_WARN("run_tools_generation_bus: summarizer failed, applying fallback pruning at step={}", step);
        options.messages = qcode::prune_context(std::move(options.messages), compact_threshold);
        est_history_tokens.reset();
        live_context = estimate_system_tokens(options.system) + estimate_tokens(options.messages);
        bus.publish<ContextSizeUpdated>({.context_tokens = static_cast<int>(live_context)});
      }
    }

    {
      // Streamed steps publish reasoning and text while the model writes.
      const bool streamed = tool_streaming && client.supports_tool_streaming();
      LOG_DEBUG("run_tools_generation_bus: step={} {}", step,
                streamed ? "stream_text" : "sync generate_text");
      const qcode::perf::Stopwatch model_watch;
      qcode::GenerateResult step_res =
          streamed ? stream_step(client, request, bus, ctx) : generate_step();
      // Latency is measured here, before tools run, so it is pure model time.
      const double step_model_ms = model_watch.ms();
      turn_model_ms += step_model_ms;
      turn_steps++;
      {
        int step_think = step_res.usage.reasoning_completion_tokens;
        if (step_think == 0 && !step_res.reasoning.empty()) {
          step_think = std::max(1, static_cast<int>(step_res.reasoning.size() / 4));
        }
        const double ttft = step_res.ttft_ms.value_or(-1.0);
        const std::string effort = options.reasoning_effort.value_or("off");
        const std::string variant = options.reasoning_variant.value_or("");
        record_model_call(&bus, ctx.session_id, model_info,
                          {.model_ms = step_model_ms,
                           .ttft_ms = ttft,
                           .input_tokens = step_res.usage.prompt_tokens,
                           .cache_read_tokens = step_res.usage.cached_prompt_tokens,
                           .cache_write_tokens = step_res.usage.cache_write_tokens,
                           .output_tokens = step_res.usage.completion_tokens,
                           .reasoning_tokens = step_think,
                           .effort = effort,
                           .variant = variant,
                           .provider = provider_id,
                           .model = usage_model_id(model_info, options.model),
                           .cost = {},  // priced by record_model_call
                           .context_tokens = static_cast<int>(std::max(
                               live_context,
                               static_cast<size_t>(
                                   std::max(0, step_res.usage.prompt_tokens))))},
                          step, streamed, step_res.is_success());
        const double tok_per_s =
            step_model_ms > 0 ? step_res.usage.completion_tokens / (step_model_ms / 1000.0) : 0.0;
        LOG_INFO("[latency] step={} mode={} model_ms={:.0f} ttft_ms={:.0f} "
                 "out_tokens={} think_tokens={} tok_per_s={:.1f} effort={} "
                 "variant={} in_tokens={} cache_read={} cache_write={} "
                 "model={} ok={}",
                 step, streamed ? "stream" : "sync", step_model_ms, ttft,
                 step_res.usage.completion_tokens, step_think, tok_per_s,
                 effort, variant, step_res.usage.prompt_tokens,
                 step_res.usage.cached_prompt_tokens,
                 step_res.usage.cache_write_tokens, options.model,
                 step_res.is_success());
      }
      PERF_LOG("step={} model_ms={:.1f} history_msgs={} prompt_tokens={} "
               "completion_tokens={} cached_tokens={}",
               step, model_watch.ms(), options.messages.size(),
               step_res.usage.prompt_tokens, step_res.usage.completion_tokens,
               step_res.usage.cached_prompt_tokens);
      if (!step_res.is_success()) {
        const std::string err = step_res.error_message();
        LOG_ERROR("run_tools_generation_bus: step={} generate_text failed: finish_reason={} error=\"{}\" provider_metadata_size={}", step, step_res.finishReasonToString(), err, step_res.provider_metadata.value_or("").size());
        // RetryPolicy returns this only when Esc cut the schedule. A hung
        // socket that later dies is a real error — show it even if Esc
        // was pressed because the UI looked wedged.
        if (err.find("Aborted by user") != std::string::npos) {
          LOG_INFO("run_tools_generation_bus: aborted at step={}", step);
          aborted = true;
          break;
        }
        // A streamed step that already showed output is not replayed: the
        // retry would show it twice.
        const bool shown = streamed && (!step_res.text.empty() ||
                                        !step_res.reasoning.empty());
        if (!auth_retried && !shown && looks_like_auth_error(err) &&
            refresh_client && refresh_client(client)) {
          auth_retried = true;
          LOG_WARN("run_tools_generation_bus: refreshed credentials, retrying step={}",
                   step);
          continue;
        }
        // Check context overflow / payload too large / HTTP 400/413
        const bool is_overflow =
            qcode::is_context_overflow_error(0, err) ||
            err.find("context_length_exceeded") != std::string::npos ||
            err.find("413") != std::string::npos ||
            ((err.find("400") != std::string::npos || err.find("invalid_request_error") != std::string::npos) &&
             (err.find("too large") != std::string::npos ||
              err.find("context") != std::string::npos ||
              err.find("maximum") != std::string::npos ||
              err.find("invalid request") != std::string::npos ||
              live_context >= (compact_threshold > 0 ? compact_threshold : 32000)));

        if (!shown && is_overflow && options.messages.size() > 2) {
          LOG_WARN("run_tools_generation_bus: context overflow at step={} ({}); forcing compaction/prune",
                   step, err);
          bus.publish<contract::ErrorOccurred>({
              .session_id = ctx.session_id,
              .message = "Context exceeded provider limit: auto-compacting and retrying...",
              .severity = "info"
          });
          bool compacted = compact_in_loop(step);
          if (!compacted) {
            const size_t target_budget = compact_threshold > 0 ? (compact_threshold * 7) / 10 : 32000;
            options.messages = qcode::prune_context(std::move(options.messages), target_budget);
            est_history_tokens.reset();
            live_context = estimate_system_tokens(options.system) + estimate_tokens(options.messages);
            bus.publish<ContextSizeUpdated>({.context_tokens = static_cast<int>(live_context)});
            compacted = true;
          }
          if (compacted) {
            continue;
          }
        }

        // Check HTTP 402 / output token credit limit
        const bool is_credit_or_tokens =
            err.find("402") != std::string::npos ||
            err.find("fewer max_tokens") != std::string::npos ||
            err.find("requires more credits") != std::string::npos;

        if (!shown && is_credit_or_tokens) {
          int affordable = 0;
          std::smatch m;
          std::regex re(R"(can only afford (\d+))");
          if (std::regex_search(err, m, re)) {
            try { affordable = std::stoi(m[1].str()); } catch (...) {}
          }
          const int current_max = options.max_tokens.value_or(32000);
          const int new_max = affordable > 0 ? std::max(1024, affordable - 100) : std::max(2048, current_max / 2);
          if (new_max < current_max) {
            options.max_tokens = new_max;
            LOG_WARN("run_tools_generation_bus: 402 credit limit at step={}, reduced max_tokens to {}, retrying",
                     step, new_max);
            bus.publish<contract::ErrorOccurred>({
                .session_id = ctx.session_id,
                .message = "Adjusted output token budget to " + std::to_string(new_max) + " (credit limit); retrying...",
                .severity = "info"
            });
            continue;
          }
        }

        // Check transient model errors (5xx, 429, timeouts, Endpoint unavailable)
        const bool is_transient =
            qcode::is_error_message_retryable(err) ||
            err.find("500") != std::string::npos ||
            err.find("502") != std::string::npos ||
            err.find("503") != std::string::npos ||
            err.find("429") != std::string::npos ||
            err.find("Endpoint is unavailable") != std::string::npos;

        const bool is_lockout = err.find("Rate limit") != std::string::npos ||
                                err.find("rate limit") != std::string::npos ||
                                err.find("quota") != std::string::npos ||
                                err.find("429") != std::string::npos ||
                                err.find("exceeded") != std::string::npos ||
                                err.find("credit balance") != std::string::npos;

        // Automatic model failover on rate limit / lockout or exhausted retries
        if (!shown && providers && (is_lockout || step_turn_retries >= kMaxStepTurnRetries)) {
          if (auto fallback = select_fallback_candidate(*providers, provider_id, options.model, tried_models)) {
            ResolvedModelClient fallback_res = resolve_model_client(
                *fallback->provider, fallback->model_info, fallback->model_id, ctx.session_id);
            if (fallback_res.ok()) {
              LOG_WARN("run_tools_generation_bus: model '{}:{}' hit limit ({}); switching turn to '{}:{}'",
                       provider_id, options.model, err, fallback->provider->id, fallback->model_id);
              bus.publish<contract::ErrorOccurred>({
                  .session_id = ctx.session_id,
                  .message = "Rate limit reached on '" + options.model + "'. Automatically switching turn to '" +
                             fallback->provider->id + ":" + fallback->model_id + "' and continuing...",
                  .severity = "warn"
              });
              qcode::session::set_session_provider_model(ctx.session_id, fallback->provider->id, fallback->model_id);
              client = std::move(fallback_res.client);
              provider_id = fallback->provider->id;
              model_info = fallback->model_info;
              options.model = fallback->model_id;
              request.model = fallback->model_id;
              tried_models.insert(fallback->provider->id + ":" + fallback->model_id);
              step_turn_retries = 0;
              continue;
            }
          }
        }

        if (!shown && is_transient && step_turn_retries < kMaxStepTurnRetries) {
          step_turn_retries++;
          const int delay_sec = step_turn_retries * 3;
          LOG_WARN("run_tools_generation_bus: transient model error at step={} ({}); retrying in {}s ({}/{})",
                   step, err, delay_sec, step_turn_retries, kMaxStepTurnRetries);
          bus.publish<contract::ErrorOccurred>({
              .session_id = ctx.session_id,
              .message = "Model error (" + format_user_facing_error(err, 60) + ") — retrying in " +
                         std::to_string(delay_sec) + "s (" + std::to_string(step_turn_retries) + "/" +
                         std::to_string(kMaxStepTurnRetries) + ")",
              .severity = "info"
          });
          const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(delay_sec);
          while (std::chrono::steady_clock::now() < until) {
            if (ctx.abort_flag && ctx.abort_flag->load()) {
              aborted = true;
              break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
          }
          if (aborted) break;
          continue;
        }

        if (step_res.finish_reason == qcode::kFinishReasonContentFilter) {
          gen_result.error =
              "Provider blocked this turn (content filter). Rephrase the "
              "prompt or switch models.";
        } else if (looks_like_auth_error(err)) {
          // Only blame Antigravity credentials when we are actually talking to
          // Antigravity — a Zen/OpenRouter ModelError(401) must not ask the
          // user to re-login with a unrelated CLI.
          if (provider_id.find("antigravity") != std::string::npos) {
            gen_result.error =
                "Authentication failed (401). Re-login with the Antigravity CLI "
                "or set ANTIGRAVITY_API_KEY, then try again. Original: " +
                err;
          } else {
            gen_result.error = "Authentication failed (401) for provider '" +
                               provider_id +
                               "'. Check its API key. Original: " + err;
          }
        } else {
          gen_result.error = !err.empty() ? err : "Provider request failed";
        }
        gen_result.provider_metadata = std::move(step_res.provider_metadata);
        break;
      }
      step_turn_retries = 0;  // Reset retries on successful step
      if (ctx.abort_flag && ctx.abort_flag->load()) {
        LOG_INFO("run_tools_generation_bus: abort after generate_text step={}",
                 step);
        aborted = true;
        break;
      }

      // Thinking tokens from this step: publish as a reasoning event BEFORE
      // the text delta so the TUI renders the thinking block above the
      // assistant text (opencode-style), and replay it in later requests.
      // A streamed step published them as they arrived.
      const size_t reasoning_chars = step_res.reasoning.size();
      if (reasoning_chars > 0 && !streamed) {
        // The parser's reasoning part carries the provider signature.
        std::string signature;
        for (const auto& message : step_res.response_messages) {
          for (const auto& part : message.content) {
            if (const auto* rp = std::get_if<qcode::ReasoningContentPart>(&part);
                rp != nullptr && !rp->signature.empty()) {
              signature = rp->signature;
            }
          }
        }
        bus.publish<ReasoningDelta>({
            .session_id = ctx.session_id,
            .text = std::move(step_res.reasoning),
            .signature = std::move(signature),
            .done = true,
        });
      }

      gen_result.usage.prompt_tokens = step_res.usage.prompt_tokens;
      if (step_res.usage.prompt_tokens > 0) {
        // The provider's count is normally exact, but some OpenAI-compatible
        // shims truncate the prompt to its tail (or report only uncached
        // tokens) and return a tiny prompt_tokens for a huge request. Never
        // let that shrink the local estimate: compaction and the TUI context
        // bar must see the real request size, or a session silently grows
        // past the model window without ever compacting.
        live_context = std::max(
            live_context, static_cast<size_t>(step_res.usage.prompt_tokens));
        bus.publish<ContextSizeUpdated>({
            .context_tokens = static_cast<int>(live_context),
        });
      }
      gen_result.usage.completion_tokens += step_res.usage.completion_tokens;
      gen_result.usage.total_tokens =
          gen_result.usage.prompt_tokens + gen_result.usage.completion_tokens;
      // Prompt-cache accounting: keep the max seen (each step reports the
      // cached prefix of that request, not a delta).
      gen_result.usage.cached_prompt_tokens =
          std::max(gen_result.usage.cached_prompt_tokens,
                   step_res.usage.cached_prompt_tokens);
      // Thinking-token accounting: sum across steps since each step outputs a new thinking block.
      if (step_res.usage.reasoning_completion_tokens > 0) {
        gen_result.usage.reasoning_completion_tokens += step_res.usage.reasoning_completion_tokens;
      } else if (reasoning_chars > 0) {
        gen_result.usage.reasoning_completion_tokens += std::max(1, static_cast<int>(reasoning_chars / 4));
      }
      // Live header: TokenUsageUpdated at loop end is too late for a
      // 30-step tool run. Zeros keep session totals from double-counting.
      if (gen_result.usage.reasoning_completion_tokens > 0 ||
          step_res.usage.cached_prompt_tokens > 0) {
        bus.publish<TokenUsageUpdated>({
            .prompt_tokens = 0,
            .completion_tokens = 0,
            .total_tokens = 0,
            .cached_prompt_tokens = step_res.usage.cached_prompt_tokens,
            .reasoning_tokens = gen_result.usage.reasoning_completion_tokens,
            .session_id = ctx.session_id,
        });
      }

      LOG_DEBUG("run_tools_generation_bus: step={} has_tool_calls={} text_len={}", step, step_res.has_tool_calls(), step_res.text.size());
      if (step_res.has_tool_calls()) {
        // Execute tool calls to produce tool results
        const qcode::perf::Stopwatch tools_watch;
        std::vector<qcode::ToolResult> executed_results =
            [&] {
              // Announce every call in call order before any runs: a fast
              // parallel tool would otherwise finish before the next call
              // starts, and the history mirrors (TUI, session rows) would
              // interleave calls and results unlike this step's message.
              if (options.on_tool_call_start) {
                for (const auto& call : step_res.tool_calls) {
                  (*options.on_tool_call_start)(call);
                }
              }
              return qcode::ToolExecutor::execute_tools_with_options(
                  step_res.tool_calls, options, /*parallel=*/true);
            }();
        double step_tools_ms = tools_watch.ms();
        turn_tools_ms += step_tools_ms;
        PERF_LOG("step={} tools_ms={:.1f} tool_calls={}", step, step_tools_ms,
                 step_res.tool_calls.size());

        // Detect true no-progress wedges only: identical calls *and* identical
        // results. Do not stop on long tool-only streaks or same-args retries
        // that return new data. Uncapped: instead of halting, inject a
        // corrective nudge so the model breaks the repetition itself.
        // (Fingerprint before the calls/results are moved into history.)
        const size_t progress_fp =
            tool_step_fingerprint(step_res.tool_calls, executed_results);
        if (last_progress_fp == progress_fp) {
          ++no_progress_repeat;
        } else {
          last_progress_fp = progress_fp;
          no_progress_repeat = 1;
        }

        // History: the assistant tool-call turn, then its results. Both are
        // moved in; tool outputs can be large.
        if (!step_res.response_messages.empty()) {
          // Parser already attached the reasoning part alongside tool calls —
          // reuse it so thinking replays across steps.
          append_message(std::move(step_res.response_messages.front()));
        } else {
          // Message::assistant_with_tools, without copying the arguments.
          qcode::MessageContent call_parts;
          call_parts.reserve(step_res.tool_calls.size() + 1);
          if (!step_res.text.empty()) {
            call_parts.emplace_back(qcode::TextContentPart{step_res.text});
          }
          for (auto& call : step_res.tool_calls) {
            call_parts.emplace_back(qcode::ToolCallContentPart{
                std::move(call.id), std::move(call.tool_name),
                std::move(call.arguments), std::move(call.thought_signature)});
          }
          append_message(qcode::Message(qcode::kMessageRoleAssistant,
                                        std::move(call_parts)));
        }
        // Message::tool_results, without copying the outputs.
        qcode::MessageContent result_parts;
        result_parts.reserve(executed_results.size());
        for (auto& res : executed_results) {
          const bool is_error = !res.is_success();
          result_parts.emplace_back(qcode::ToolResultContentPart{
              std::move(res.tool_call_id), std::move(res.result), is_error});
        }
        append_message(
            qcode::Message(qcode::kMessageRoleUser, std::move(result_parts)));

        constexpr int kNoProgressNudgeAfter = 2;
        constexpr int kMaxNoProgressRepeats = 4;
        if (no_progress_repeat >= kMaxNoProgressRepeats) {
          LOG_WARN(
              "run_tools_generation_bus: no-progress tool loop stuck after {} "
              "identical repeats (step={}); stopping loop",
              no_progress_repeat, step);
          stuck = true;
        } else if (no_progress_repeat >= kNoProgressNudgeAfter) {
          LOG_WARN(
              "run_tools_generation_bus: no-progress tool loop repeating "
              "(no_progress_repeat={} step={}); nudging for a different approach",
              no_progress_repeat, step);
          append_message(qcode::Message::user(
              "[System Note: Your previous tool call produced the exact same result. "
              "Do not repeat the identical call or command; change parameters, "
              "try a different approach, inspect a different file, or conclude if finished.]"));
        }

        // Re-publish the live context size after each tool call so the TUI's
        // context window updates dynamically as messages are appended.
        // live_context already includes the tool result appended above; the
        // heuristic fallback is only for an uninitialised/empty estimate.
        {
            if (live_context == 0) {
                if (!est_history_tokens) {
                    est_history_tokens = estimate_tokens(options.messages);
                }
                live_context = estimate_system_tokens(options.system) +
                               *est_history_tokens;
            }
            bus.publish<ContextSizeUpdated>(
                {.context_tokens = static_cast<int>(live_context)});
            LOG_INFO("run_tools_generation_bus: step={} live context={} tokens",
                     step, live_context);
        }

        publish_step_text(std::move(step_res.text), streamed);
        if (stuck) break;
        inject_queued_prompts();
      } else {
        no_progress_repeat = 0;
        last_progress_fp.reset();
        const size_t text_len = step_res.text.size();
        const bool wants_continue =
            should_auto_continue_build(auto_continues, step_res.text);
        append_message(qcode::Message::assistant(step_res.text));
        publish_step_text(std::move(step_res.text), streamed);
        if (inject_queued_prompts()) {
          // The queued prompt is the next request's input; keep going.
        } else if (wants_continue) {
          ++auto_continues;
          LOG_INFO(
              "run_tools_generation_bus: auto-continue {} after text-only "
              "stop (text_len={})",
              auto_continues, text_len);
          append_message(qcode::Message::user(std::string(kBuildContinueNudge)));
        } else if (!is_child_turn && TaskTool::has_running_tasks(ctx.session_id)) {
          LOG_INFO("run_tools_generation_bus: background task(s) active for lead {}; waiting for report/notice",
                   ctx.session_id);
          bus.publish<ErrorOccurred>({
              .session_id = ctx.session_id,
              .message = "Monitoring subagent execution in background...",
              .severity = "info"
          });
          TaskTool::wait_for_notices_or_tasks(ctx.session_id, std::chrono::seconds(30), ctx.abort_flag);
          if (ctx.abort_flag && ctx.abort_flag->load()) {
            aborted = true;
            break;
          }
        } else {
          LOG_DEBUG(
              "run_tools_generation_bus: step={} no tool calls, finishing",
              step);
          finished = true;
        }
      }


    }
    step++;
  }

  LOG_DEBUG("run_tools_generation_bus: loop complete steps={} total_text_len={} tool_calls={} aborted={} stuck={}",
           step, text_chars, ctx.tool_call_count, aborted, stuck);

  // If we reached the tool step limit without producing any text, synthesize a
  // final textual summary of the findings with tools disabled so the turn completes
  // naturally instead of leaving the user with an empty error.
  const bool capped = (max_steps > 0);
  if (!aborted && !stuck && !finished && capped && step >= max_steps &&
      text_chars == 0) {
    LOG_INFO("run_tools_generation_bus: step cap reached ({} steps); synthesizing final response without tools",
             max_steps);
    // The loop is over: reuse its request with tools off and a closing note.
    options.tools.clear();
    options.on_retry.reset();
    options.messages.push_back(qcode::Message::user(
        "[System Note: You have reached the maximum tool steps for this turn. Please summarize your progress, key findings, what changes were made, and your next recommended steps directly to the user now without requesting any further tools.]"
    ));

    const qcode::perf::Stopwatch synth_watch;
    auto synth_res = client.generate_text(options);
    record_model_call(&bus, ctx.session_id, model_info,
                      model_call_usage(options, synth_res, provider_id, model_info,
                                       synth_watch.ms()),
                      step, false, synth_res.is_success());
    if (synth_res.is_success() && !synth_res.text.empty()) {
      finished = true;
      gen_result.usage.prompt_tokens = synth_res.usage.prompt_tokens;
      gen_result.usage.completion_tokens += synth_res.usage.completion_tokens;
      gen_result.usage.total_tokens =
          gen_result.usage.prompt_tokens + gen_result.usage.completion_tokens;
      publish_step_text(std::move(synth_res.text));
    }
  }

  if (aborted) {
    flush_inflight_tools();
    bus.publish<ErrorOccurred>({
        .session_id = ctx.session_id,
        .message = "Generation stopped",
        .severity = "warning"
    });
    bus.publish<MessageDelta>({
        .session_id = ctx.session_id,
        .text = "",
        .done = true
    });
    bus.publish<SessionStatusChanged>({
        .session_id = ctx.session_id,
        .status = "idle"
    });
    return;
  }

  if (stuck) {
    bus.publish<ErrorOccurred>({
        .session_id = ctx.session_id,
        .message =
            "Stopped: tool calls produced no new progress (same calls and "
            "results repeated). Try a clearer prompt, /compact, or press r "
            "to retry.",
        .severity = "warning"
    });
    bus.publish<MessageDelta>({
        .session_id = ctx.session_id,
        .text = "",
        .done = true
    });
    bus.publish<SessionStatusChanged>({
        .session_id = ctx.session_id,
        .status = "idle"
    });
    return;
  }

  // Every non-error exit leaves gen_result successful, so the error string
  // alone decides the outcome.
  const bool fatal_error =
      gen_result.error.has_value() && !gen_result.error->empty();

  if (fatal_error) {
    const std::string raw = gen_result.error_message();
    flush_inflight_tools("Turn interrupted by error: " + format_user_facing_error(raw, 60));
    if (gen_result.provider_metadata.has_value() &&
        !gen_result.provider_metadata->empty()) {
      LOG_ERROR("run_tools_generation_bus: error occurred: {} [Response] {}",
                raw, gen_result.provider_metadata->substr(0, 500));
    } else {
      LOG_ERROR("run_tools_generation_bus: error occurred: {}", raw);
    }
    bus.publish<ErrorOccurred>({
        .session_id = ctx.session_id,
        .message = format_user_facing_error(raw),
        .severity = "error"
    });
    bus.publish<MessageDelta>({
        .session_id = ctx.session_id,
        .text = "",
        .done = true
    });
  } else if (!finished && capped && step >= max_steps) {
    if (text_chars == 0) {
      publish_step_text(
          "I reached the tool execution limit (" + std::to_string(max_steps) +
          " steps) for this turn while working on your request. Send 'continue' to proceed with the next steps.");
    }
    bus.publish<MessageDelta>({
        .session_id = ctx.session_id,
        .text = "",
        .done = true
    });
  } else if (text_chars > 0) {
    LOG_DEBUG("run_tools_generation_bus: publishing final MessageDelta text_len={}", text_chars);
    bus.publish<MessageDelta>({
        .session_id = ctx.session_id,
        .text = "",
        .done = true
    });
  } else {
    // LLM produced no text and no tool output. Surface a non-error notice
    // instead of leaving the user with a silently blank turn.
    LOG_WARN("run_tools_generation_bus: model returned empty response (no text, no tool output)");
    bus.publish<ErrorOccurred>({
        .session_id = ctx.session_id,
        .message = "The model returned an empty response (no text generated).",
        .severity = "warning"
    });
  }

  {
    const double wall_ms = std::chrono::duration<double, std::milli>(
                               std::chrono::steady_clock::now() - turn_start)
                               .count();
    LOG_INFO("[latency] turn steps={} model_ms_total={:.0f} tool_ms_total={:.0f} "
             "wall_ms={:.0f} out_tokens={} think_tokens_total={} effort={} "
             "model={} ok={}",
             turn_steps, turn_model_ms, turn_tools_ms, wall_ms,
             gen_result.usage.completion_tokens,
             gen_result.usage.reasoning_completion_tokens,
             options.reasoning_effort.value_or("off"), options.model,
             !fatal_error && !aborted);
    if (!aborted) {
      qcode::session::record_generation_turn(options.model, provider_id,
                                             !fatal_error, stuck,
                                             turn_steps > 0 ? turn_model_ms / turn_steps : 0.0);
    }
  }
  bus.publish<TokenUsageUpdated>({
      .prompt_tokens = gen_result.usage.prompt_tokens,
      .completion_tokens = gen_result.usage.completion_tokens,
      .total_tokens = gen_result.usage.total_tokens,
      .cached_prompt_tokens = gen_result.usage.cached_prompt_tokens,
      .reasoning_tokens = gen_result.usage.reasoning_completion_tokens,
      .session_id = ctx.session_id,
  });
  bus.publish<SessionStatusChanged>({
      .session_id = ctx.session_id,
      .status = fatal_error ? "error" : "idle"
  });
}

// ──────────────────────────────────────────────────────────────
//  Non-tools streaming generation path (bus version)
// ──────────────────────────────────────────────────────────────
static void run_stream_generation_bus(qcode::Client& client,
                                       qcode::GenerateOptions gen_options,
                                       bus::BusPort& bus,
                                       GenerationContext& ctx,
                                       const std::string& provider_id = "",
                                       const ModelInfo* model_info = nullptr) {
  qcode::StreamOptions stream_options(std::move(gen_options));
  auto gen_start_time = std::chrono::high_resolution_clock::now();
  auto stream = client.stream_text(stream_options);
  LOG_DEBUG("run_stream_generation_bus: streaming model={} system={}", stream_options.model, stream_options.system.size());

  // Do not call stream.has_error()/error_message() here: those iterate the
  // whole stream and would discard Cursor/Grok text deltas before the UI
  // loop below can publish them.

  std::string text_buffer;
  size_t text_size = 0;
  auto last_text_flush = std::chrono::steady_clock::now();
  constexpr auto kFlushInterval = std::chrono::milliseconds(33);


  double ttft_ms = -1.0;
  int stream_out_tokens = 0;
  int stream_think_tokens = 0;
  int stream_in_tokens = 0;
  int stream_cache_read = 0;
  int stream_cache_write = 0;
  bool stream_ok = true;

  auto flush_text = [&]() {

    if (text_buffer.empty()) return;
    LOG_DEBUG("ChatBus: flush_text buffer_size={}", text_buffer.size());
    bus.publish<MessageDelta>({
        .session_id = ctx.session_id,
        .text = std::move(text_buffer),
        .done = false
    });
    text_buffer.clear();
  };

  std::string reasoning_buffer;
  size_t reasoning_chars = 0;
  bool has_reasoning = false;
  std::string last_reasoning_signature;
  auto last_reasoning_flush = std::chrono::steady_clock::now();
  auto flush_reasoning = [&]() {
    if (reasoning_buffer.empty()) return;
    LOG_DEBUG("ChatBus: flush_reasoning buffer_size={}", reasoning_buffer.size());
    bus.publish<ReasoningDelta>({
        .session_id = ctx.session_id,
        .text = std::move(reasoning_buffer),
        .signature = last_reasoning_signature,
        .done = false
    });
    reasoning_buffer.clear();
  };

  bool aborted = false;
  for (const auto& event : stream) {
    if (ctx.abort_flag && ctx.abort_flag->load()) {
      LOG_INFO("run_stream_generation_bus: abort requested");
      aborted = true;
      stream.stop();
      break;
    }
    if (ctx.has_queued_work && ctx.has_queued_work()) {
      LOG_INFO(
          "run_stream_generation_bus: queued prompt pending; ending turn "
          "so it can start");
      stream.stop();
      break;
    }

    if (event.is_text_delta()) {
      if (ttft_ms < 0.0) {
        ttft_ms = std::chrono::duration<double, std::milli>(std::chrono::high_resolution_clock::now() - gen_start_time).count();
      }

      text_buffer += event.text_delta;
      text_size += event.text_delta.size();
      auto now = std::chrono::steady_clock::now();
      if (now - last_text_flush >= kFlushInterval) {
        flush_text();
        last_text_flush = now;
      }

    } else if (event.is_reasoning_delta()) {
      if (ttft_ms < 0.0) {
        ttft_ms = std::chrono::duration<double, std::milli>(std::chrono::high_resolution_clock::now() - gen_start_time).count();
      }

      // OpenRouter encrypts reasoning as [REDACTED]; drop those chunks.
      const std::string& chunk = event.text_delta;
      if (chunk.find("[REDACTED]") != std::string::npos) {
        LOG_DEBUG("ChatBus: dropping redacted reasoning chunk");
      } else {
        reasoning_buffer += chunk;
        reasoning_chars += chunk.size();
        has_reasoning = true;
        if (event.metadata.has_value() && !event.metadata->empty()) {
          last_reasoning_signature = *event.metadata;
        }
        LOG_DEBUG("ChatBus: reasoning_delta buffer_size={}", reasoning_buffer.size());
        auto now = std::chrono::steady_clock::now();
        if (now - last_reasoning_flush >= kFlushInterval) {
          flush_reasoning();
          last_reasoning_flush = now;
        }
      }
    } else if (event.is_tool_call()) {
      flush_text();
      nlohmann::json args = nlohmann::json::object();
      if (!event.tool_payload.empty()) {
        try {
          args = nlohmann::json::parse(event.tool_payload);
        } catch (...) {
          args = event.tool_payload;
        }
      }
      bus.publish<ToolCallStarted>({
          .session_id = ctx.session_id,
          .tool_call_id = event.tool_call_id,
          .tool_name = event.tool_name,
          .arguments = std::move(args),
      });
    } else if (event.is_tool_result()) {
      nlohmann::json result = nlohmann::json::object();
      if (!event.tool_payload.empty()) {
        try {
          result = nlohmann::json::parse(event.tool_payload);
        } catch (...) {
          result = event.tool_payload;
        }
      }
      bus.publish<ToolCallCompleted>({
          .session_id = ctx.session_id,
          .tool_call_id = event.tool_call_id,
          .tool_name = event.tool_name,
          .result = std::move(result),
          .is_error = event.tool_is_error,
          .duration_ms = 0.0,
      });
    } else if (event.is_error()) {
      const std::string raw =
          (event.error.has_value() && !event.error->empty())
              ? *event.error
              : "Error during streaming";
      LOG_ERROR("run_stream_generation_bus: stream error: {}", raw);
      flush_text();
      flush_reasoning();
      bus.publish<ErrorOccurred>({
          .session_id = ctx.session_id,
          .message = format_user_facing_error(raw),
          .severity = "error"
      });

      double latency_ms = std::chrono::duration<double, std::milli>(
                              std::chrono::high_resolution_clock::now() -
                              gen_start_time)
                              .count();
      stream_ok = false;
      record_model_call(&bus, ctx.session_id, model_info,
                        {.model_ms = latency_ms,
                         .ttft_ms = ttft_ms,
                         .input_tokens = stream_in_tokens,
                         .cache_read_tokens = stream_cache_read,
                         .cache_write_tokens = stream_cache_write,
                         .output_tokens = stream_out_tokens,
                         .reasoning_tokens = stream_think_tokens,
                         .effort = stream_options.reasoning_effort.value_or("off"),
                         .variant = stream_options.reasoning_variant.value_or(""),
                         .provider = provider_id,
                         .model = usage_model_id(model_info, stream_options.model),
                         .cost = {}},  // priced by record_model_call
                        1, true, stream_ok);
      LOG_INFO("[latency] turn steps=1 mode=stream model_ms_total={:.0f} ttft_ms={:.0f} "
               "out_tokens={} think_tokens_total={} effort={} model={} ok=false",
               latency_ms, ttft_ms, stream_out_tokens, stream_think_tokens,
               stream_options.reasoning_effort.value_or("off"), stream_options.model);

      qcode::session::record_generation_turn(stream_options.model, provider_id,
                                             false, false, latency_ms);
      return;

    } else if (event.is_finish() && event.usage.has_value()) {
      LOG_DEBUG("run_stream_generation_bus: stream finished text_len={}", text_buffer.size());
      flush_text();
      int think_tokens = event.usage->reasoning_completion_tokens;
      if (think_tokens == 0 && reasoning_chars > 0) {
        think_tokens = std::max(1, static_cast<int>(reasoning_chars / 4));
      }
      stream_out_tokens = event.usage->completion_tokens;
      stream_think_tokens = think_tokens;
      stream_in_tokens = event.usage->prompt_tokens;
      stream_cache_read = event.usage->cached_prompt_tokens;
      stream_cache_write = event.usage->cache_write_tokens;
      bus.publish<TokenUsageUpdated>({
          .prompt_tokens = event.usage->prompt_tokens,
          .completion_tokens = event.usage->completion_tokens,
          .total_tokens = event.usage->total_tokens,
          .cached_prompt_tokens = event.usage->cached_prompt_tokens,
          .reasoning_tokens = think_tokens,
          .session_id = ctx.session_id,
      });
    }
  }

  flush_text();
  flush_reasoning();
  if (aborted) {
    bus.publish<ErrorOccurred>({
        .session_id = ctx.session_id,
        .message = "Generation stopped",
        .severity = "warning"
    });
  } else if (text_size == 0 && !has_reasoning) {
    LOG_WARN(
        "run_stream_generation_bus: empty response model={} text_len=0",
        stream_options.model);
    bus.publish<ErrorOccurred>({
        .session_id = ctx.session_id,
        .message = "The model returned an empty response (no text generated).",
        .severity = "warning"
    });
  }
  LOG_INFO(
      "run_stream_generation_bus: complete text_len={} reasoning_chars={} "
      "aborted={}",
      text_size, reasoning_chars, aborted);
  {
    const double latency_ms = std::chrono::duration<double, std::milli>(
                                  std::chrono::high_resolution_clock::now() -
                                  gen_start_time)
                                  .count();
    const std::string effort = stream_options.reasoning_effort.value_or("off");
    record_model_call(&bus, ctx.session_id, model_info,
                      {.model_ms = latency_ms,
                       .ttft_ms = ttft_ms,
                       .input_tokens = stream_in_tokens,
                       .cache_read_tokens = stream_cache_read,
                       .cache_write_tokens = stream_cache_write,
                       .output_tokens = stream_out_tokens,
                       .reasoning_tokens = stream_think_tokens,
                       .effort = effort,
                       .variant = stream_options.reasoning_variant.value_or(""),
                       .provider = provider_id,
                       .model = usage_model_id(model_info, stream_options.model),
                       .cost = {}},  // priced by record_model_call
                      0, true, !aborted);
    LOG_INFO("[latency] turn steps=1 mode=stream model_ms_total={:.0f} ttft_ms={:.0f} "
             "out_tokens={} think_tokens_total={} effort={} model={} ok={}",
             latency_ms, ttft_ms, stream_out_tokens, stream_think_tokens,
             effort, stream_options.model, !aborted);
    if (!aborted) {
      qcode::session::record_generation_turn(stream_options.model, provider_id,
                                             true, false, latency_ms);
    }
  }
  bus.publish<MessageDelta>({
      .session_id = ctx.session_id,
      .text = "",
      .done = true
  });

  if (has_reasoning) {
    bus.publish<ReasoningDelta>({
        .session_id = ctx.session_id,
        .text = "",
        .signature = last_reasoning_signature,
        .done = true
    });
  }

  bus.publish<SessionStatusChanged>({
      .session_id = ctx.session_id,
      .status = "idle"
  });
}

// ──────────────────────────────────────────────────────────────
//  Public entry point — resolve a provider Client, then generate
// ──────────────────────────────────────────────────────────────
void run_generation_with_bus(
    const std::string& provider_name,
    const std::string& model_id,
    const std::string& system_prompt,
    qcode::Messages messages,
    bool enable_tools,
    const std::vector<ProviderInfo>& providers,
    bus::BusPort& bus,
    GenerationContext& ctx)
{
  // Always return the session to idle, even on early auth/resolve failures.
  struct IdleGuard {
    bus::BusPort& bus;
    std::string session_id;
    ~IdleGuard() {
      bus.publish<SessionStatusChanged>({
          .session_id = session_id,
          .status = "idle",
      });
    }
  } idle_guard{bus, ctx.session_id};
  (void)idle_guard;

  try {
    bus.publish<SessionStatusChanged>({
        .session_id = ctx.session_id,
        .status = "generating"
    });

    // ── Resolve provider & API key ──
    qcode::providers::register_authenticated_providers();
    qcode::Client client;
    std::string provider_id;
    std::string resolved_model_id = model_id;
    const qcode::ModelInfo* resolved_model = nullptr;
    qcode::providers::ProviderOptions provider_options;

    for (const auto& p : providers) {
      if (p.id == provider_name || p.name == provider_name) {
        provider_id = p.id;
        provider_options.base_url = p.api_url;
        provider_options.api_key = p.api_key;
        provider_options.headers = p.headers;
        provider_options.protocol = p.protocol;
        provider_options.project_id = p.project_id;
        for (const auto& m : p.models) {
          if (m.id == model_id || m.name == model_id ||
              ProviderTransform::cursor_picker_id(model_id) == m.id ||
              ProviderTransform::cursor_picker_id(m.id) == model_id) {
            resolved_model_id = m.id;
            resolved_model = &m;
            if (!m.protocol.empty()) {
              provider_options.protocol = m.protocol;
            }
            break;
          }
        }
        break;
      }
    }
    if (provider_id == "cursor" && provider_options.api_key.empty()) {
      provider_options.api_key = get_cursor_access_token();
    } else if ((provider_id == "anthropic" || provider_name == "Anthropic") &&
               (provider_options.api_key.empty() || provider_options.api_key.starts_with("sk-ant-oat"))) {
      provider_options.api_key = get_anthropic_token(/*force_refresh=*/false);
    } else if ((provider_id == "openai" || provider_name == "OpenAI") &&
               provider_options.api_key.empty()) {
      const char* key = std::getenv("OPENAI_API_KEY");
      if (key && *key) {
        provider_options.api_key = key;
      }
    }

    std::string parent_session_id;
    std::string workspace = ctx.workspace;
    if (!ctx.session_id.empty()) {
      parent_session_id = qcode::session::get_parent_session_id(ctx.session_id);
      if (workspace.empty()) {
        workspace = qcode::session::get_session_workspace(ctx.session_id);
      }
    }
    const auto call = prepare_provider_call(
        provider_options, provider_id, resolved_model_id, ctx.session_id,
        parent_session_id, workspace);
    resolved_model_id = call.wire_model_id;

    LOG_INFO("generation_service: provider={} model={} protocol={} path={} api={}",
             provider_id, resolved_model_id, provider_options.protocol,
             provider_options.completions_path.empty()
                 ? "(default)"
                 : provider_options.completions_path,
             provider_options.base_url);

    if (provider_id.empty()) {
      const std::string msg = provider_name.empty()
                                  ? "No provider selected"
                                  : ("Unknown provider: " + provider_name);
      bus.publish<ErrorOccurred>({
          .session_id = ctx.session_id,
          .message = msg,
          .severity = "error"
      });
      return;
    }

    // Provider registry is populated once at startup (see main.cpp). Resolve the
    // provider client via the central registry (auth + base URL handled per
    // provider). Errors are surfaced on the bus.
    auto resolution =
        qcode::providers::ProviderRegistry::instance().resolve(provider_id,
                                                             provider_options);
    if (!resolution.ok()) {
      bus.publish<ErrorOccurred>({
          .session_id = ctx.session_id,
          .message = resolution.error,
          .severity = "error"
      });
      return;
    }
    client = std::move(resolution.client);

    if (resolved_model_id.empty()) {
      bus.publish<ErrorOccurred>({
          .session_id = ctx.session_id,
          .message =
              "No model id selected for provider '" + provider_id +
              "'. Pick a model with /model — OpenCode Zen rejects an empty "
              "model field (401 ModelError).",
          .severity = "error"});
      return;
    }

    LOG_INFO("ChatBus: provider={}, model={}, tools={}", provider_id, resolved_model_id, enable_tools);

    // ── Build common base options ──
    qcode::GenerateOptions base_opts;
    base_opts.model = resolved_model_id;

    // ── Agent mode: normal (default), orchestrator, or subagent (child session) ──
    const std::string agent_mode = normalize_agent_mode(ctx.agent_mode);
    const bool is_subagent = (agent_mode == kAgentRoleSubagent) ||
                             (!ctx.session_id.empty() && qcode::session::is_child_session(ctx.session_id));
    const bool is_orchestrator = !is_subagent && agent_mode == kAgentModeOrchestrator;
    // Prompt-cache prefix: single source of truth shared with compaction
    // (build_cache_replay_request) so both requests stay byte-identical.
    base_opts.system = build_turn_system_prompt(system_prompt, is_subagent, providers,
                                                provider_id, resolved_model_id, agent_mode,
                                                workspace);
    if (is_subagent) {
        LOG_INFO("ChatBus: agent_mode=subagent (focused worker)");
    } else if (is_orchestrator) {
        LOG_INFO("ChatBus: agent_mode=orchestrator (lead coordinator with parallel subagents)");
    } else {
        LOG_INFO("ChatBus: agent_mode=normal (single agent, no delegation)");
    }

    Model transform_model(resolved_model_id, provider_id);
    base_opts.messages = ProviderTransform::normalize_messages(std::move(messages), transform_model);
    // Sampling + output budget: shared with compaction (turn_prefix.h).
    apply_turn_sampling(base_opts, resolved_model, transform_model);
    base_opts.workspace = ctx.workspace;
    base_opts.session_id = ctx.session_id;
    base_opts.abort_flag = ctx.abort_flag;
    base_opts.has_queued_work = ctx.has_queued_work;

    // ── Extended thinking / reasoning ──
    // Session /variant (or the model's configured default when unset),
    // resolved through opencode.json; see apply_variant_options.
    apply_variant_options(base_opts, resolved_model, ctx.reasoning_mode,
                          resolved_model_id);

    // ── Dispatch ──
    // ServerSideDuplex providers (e.g. Cursor AgentService) own their autonomous tool loop.
    // Wrapping them in qcode's local tool loop is useless (no tool_calls returned)
    // and can truncate multi-step agent turns. Always stream ServerSideDuplex providers.
    // Still attach bash+task definitions and the subagent runner so Cursor exec
    // can invoke `task` the same way the local tool loop does.
    const bool is_server_duplex_agent =
        (client.tool_execution_model() == ToolExecutionModel::ServerSideDuplex);
    if (enable_tools) {
      const bool supports_vision = (resolved_model != nullptr && resolved_model->vision);
      // Prompt-cache prefix: same builder compaction uses to replay tools.
      const ToolConfig tool_cfg = turn_tool_config(is_subagent, agent_mode, supports_vision);
      const bool enable_task_tool = tool_cfg.enable_task;
      base_opts.tools = ToolCatalog::build_definitions(tool_cfg);
      int max_tool_steps = 0;
      if (const char* env_steps = std::getenv("QCODE_MAX_STEPS")) {
        try {
          const int v = std::stoi(env_steps);
          if (v >= 0) max_tool_steps = v;
        } catch (...) {}
      }
      base_opts.max_steps = max_tool_steps;

      if (enable_task_tool) {
        base_opts.subagent_runner = make_subagent_runner(
            {std::make_shared<std::vector<ProviderInfo>>(providers), provider_id,
             resolved_model_id, ctx.workspace});
      }
    }
    if (enable_tools && !is_server_duplex_agent) {
      auto refresh_client = [&](qcode::Client& out_client) -> bool {
        // Re-read Antigravity OAuth (force refresh on 401).
        if (provider_id.find("antigravity") != std::string::npos ||
            provider_name.find("Antigravity") != std::string::npos) {
          const auto fresh = get_antigravity_token(/*force_refresh=*/true);
          if (fresh.empty()) {
            LOG_ERROR("generation_service: Antigravity token refresh returned empty");
            return false;
          }
          provider_options.api_key = fresh;
        } else if (provider_id == "anthropic" || provider_name == "Anthropic") {
          const auto fresh = get_anthropic_token(/*force_refresh=*/true);
          if (fresh.empty()) {
            LOG_ERROR("generation_service: Anthropic token refresh returned empty");
            return false;
          }
          provider_options.api_key = fresh;
        }
        auto resolution =
            qcode::providers::ProviderRegistry::instance().resolve(
                provider_id, provider_options);
        if (!resolution.ok()) {
          LOG_ERROR("generation_service: credential refresh failed: {}", resolution.error);
          return false;
        }
        out_client = std::move(resolution.client);
        LOG_INFO("generation_service: refreshed provider credentials for {}", provider_id);
        return true;
      };
      run_tools_generation_bus(client, std::move(base_opts), bus, ctx,
                               refresh_client, provider_id, resolved_model, &providers);
    } else {
      if (is_server_duplex_agent) {
        LOG_INFO("ChatBus: ServerSideDuplex native agent stream (session_id={})",
                 ctx.session_id);
        bus.publish<SessionStatusChanged>({
            .session_id = ctx.session_id,
            .status = "agent",
        });
      }
      run_stream_generation_bus(client, std::move(base_opts), bus, ctx, provider_id,
                                resolved_model);
    }

    // Nested helpers usually publish idle themselves; a second idle from the
    // guard is harmless and covers early-return / fatal paths that forget it.

  } catch (const std::exception& e) {
    std::string err_msg = e.what();
    bus.publish<ErrorOccurred>({
        .session_id = ctx.session_id,
        .message = "Exception: " + err_msg,
        .severity = "error"
    });
  }
}

// ════════════════════════════════════════════════════════════════════════════
//  GenerationService implementation
// ════════════════════════════════════════════════════════════════════════════

void qcode::GenerationService::run_generation(
    const std::string& provider_name,
    const std::string& model_id,
    const std::string& system_prompt,
    qcode::Messages messages,
    bool enable_tools,
    GenerationContext& ctx)
{
    qcode::run_generation_with_bus(provider_name, model_id, system_prompt,
                            std::move(messages), enable_tools, providers_, bus_, ctx);
}
} // namespace qcode
