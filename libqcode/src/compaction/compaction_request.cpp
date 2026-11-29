#include <qcode/compaction/compaction_request.h>

#include "generation/stream_step.h"

#include <qcode/core/stream_options.h>
#include <qcode/generation/turn_prefix.h>
#include <qcode/transform/provider_transform.h>
#include <qcode/session/session_store.h>
#include <qcode/session/prompt_files.h>
#include <qcode/session/task_notes.h>

#include <chrono>
#include <cstdlib>
#include <string_view>

#include <filesystem>
#include <fstream>

namespace qcode {
namespace compaction {

std::string directive() {
  // Text: libqcode/prompts/compaction.md (or its override). The loader strips
  // the file's final newline; the directive keeps it, as before.
  return load_prompt("compaction").text + "\n";
}

std::string handoff_path(const std::string& session_id) {
  namespace fs = std::filesystem;
  std::string ws = session::get_session_workspace(session_id);
  std::error_code ec;
  fs::path root = ws.empty() ? fs::current_path(ec) : fs::path(ws);
  // New per-task layout: the handoff belongs next to the task's other outputs.
  const auto notes = task_notes::resolve(root.string());
  if (notes.exists && !notes.task_dir.empty()) {
    return (fs::path(notes.task_dir) / "artifacts" /
            ("handoff-" + session_id + ".md"))
        .string();
  }
  return (root / "scratchpad" / ("handoff-" + session_id + ".md")).string();
}

std::string write_handoff(const std::string& session_id,
                          const std::string& summary) {
  namespace fs = std::filesystem;
  const fs::path path = handoff_path(session_id);
  std::error_code ec;
  fs::create_directories(path.parent_path(), ec);
  if (ec) return {};
  std::ofstream out(path);
  if (!out) return {};
  out << "# qcode compacted handoff\n\n" << summary << "\n";
  return out ? path.string() : std::string{};
}

GenerateOptions build_cache_replay_request(const CacheReplayInput& input,
                                           const std::string& wire_model,
                                           const std::string& provider_id,
                                           Messages history) {
  const bool is_subagent =
      input.is_subagent || (input.agent_mode == "subagent");

  static const std::vector<ProviderInfo> kNoProviders;

  GenerateOptions opts;
  opts.model = wire_model;
  // Byte-identical to ChatBus's system prompt for the same inputs. The turn
  // appended the runtime environment block from its workspace, so replay it
  // here too (get_session_workspace is the same source ChatBus falls back to).
  const std::string workspace = session::get_session_workspace(input.session_id);
  opts.system = build_turn_system_prompt(input.system_prompt, is_subagent,
                                         input.providers ? *input.providers
                                                         : kNoProviders,
                                         "", "", input.agent_mode, workspace);
  // Replay the history through the same normalization pass the live turn
  // uses, then append the directive as the trailing user message.
  const Model transform_model(wire_model, provider_id);
  opts.messages =
      ProviderTransform::normalize_messages(std::move(history), transform_model);
  opts.messages.push_back(Message::user(directive()));
  // Same request parameters as the turn (generation_service run_generation):
  // a summarizer without the turn's thinking settings would drop the signed
  // thinking blocks from the replayed history and miss the message cache;
  // the variant prompt rides on the system prompt.
  apply_turn_sampling(opts, input.model, transform_model);
  apply_variant_options(opts, input.model, input.reasoning_mode, wire_model);
  // Same tool schemas as the last routed request — tool definitions are
  // part of the cacheable prefix (and Zen requires bash/read declared).
  if (input.enable_tools) {
    opts.tools = build_turn_tools(is_subagent, input.agent_mode,
                                  input.vision_supported);
  }
  opts.session_id = input.session_id;
  opts.max_steps = 1;  // single wire call; tools are declared, never executed
  return opts;
}

size_t auto_compact_threshold(const ModelInfo* model) {
  if (model == nullptr || !model->auto_compact) return 0;
  const size_t configured =
      model->compact_threshold > 0 ? static_cast<size_t>(model->compact_threshold) : 0;
  if (model->context_window <= 0) return configured;
  const size_t window = static_cast<size_t>(model->context_window);
  // Room for the reply: the request's output budget, kept between 10% and
  // 25% of the window.
  const auto out = ProviderTransform::max_output_tokens(*model);
  const size_t out_tokens = out ? static_cast<size_t>(*out) : 0;
  const size_t reserve = std::max(window / 10, std::min(out_tokens, window / 4));
  const size_t cap = window > reserve ? window - reserve : window / 2;
  return configured > 0 ? std::min(configured, cap) : cap;
}

GenerateOptions build_in_loop_request(const GenerateOptions& step_request) {
  GenerateOptions opts = step_request;
  opts.messages.push_back(Message::user(directive()));
  opts.prompt.clear();
  opts.max_steps = 1;
  opts.on_step_finish.reset();
  opts.on_tool_call_start.reset();
  opts.on_tool_call_finish.reset();
  opts.on_tool_call_confirm.reset();
  opts.on_retry.reset();
  opts.subagent_runner = nullptr;
  opts.has_queued_work = nullptr;
  return opts;
}

namespace {

std::string trim_head_tail(const std::string& text, size_t max_chars) {
  const std::string marker = "\n[... truncated ...]\n";
  if (max_chars <= marker.size()) return text.substr(0, max_chars);
  const size_t avail = max_chars - marker.size();
  const size_t head = avail * 2 / 3;
  const size_t tail = avail - head;
  return text.substr(0, head) + marker + text.substr(text.size() - tail);
}

bool find_log_section(const std::string& text, size_t& heading_pos,
                      size_t& body_pos) {
  size_t pos = 0;
  while (pos < text.size()) {
    size_t found = std::string::npos;
    if (pos == 0 && text.compare(0, 6, "## Log") == 0) {
      found = 0;
    } else {
      found = text.find("\n## Log", pos);
      if (found != std::string::npos) ++found;
    }
    if (found == std::string::npos) return false;
    const size_t after = found + 6;
    if (after == text.size()) {
      heading_pos = found;
      body_pos = after;
      return true;
    }
    if (text[after] == '\n') {
      heading_pos = found;
      body_pos = after + 1;
      return true;
    }
    if (text.compare(after, 2, "\r\n") == 0) {
      heading_pos = found;
      body_pos = after + 2;
      return true;
    }
    pos = after;
  }
  return false;
}

std::string trim_task_file(const std::string& text, size_t max_chars) {
  if (text.size() <= max_chars) return text;

  size_t heading_pos = 0;
  size_t body_pos = 0;
  if (!find_log_section(text, heading_pos, body_pos)) {
    return trim_head_tail(text, max_chars);
  }

  const std::string_view prefix(text.data(), heading_pos);
  if (prefix.find("## Tasks") == std::string_view::npos &&
      prefix.find("## Systems") == std::string_view::npos &&
      prefix.find("## Result") == std::string_view::npos) {
    return trim_head_tail(text, max_chars);
  }

  // The sections themselves already exceed the cap: keep the start of the
  // sections (Tasks, ...) and the end (Result), dropping the whole Log.
  if (body_pos > max_chars) {
    return trim_head_tail(text.substr(0, body_pos), max_chars);
  }

  std::vector<std::string_view> lines;
  size_t cur = body_pos;
  while (cur < text.size()) {
    const size_t nl = text.find('\n', cur);
    if (nl == std::string::npos) {
      lines.emplace_back(text.data() + cur, text.size() - cur);
      break;
    }
    lines.emplace_back(text.data() + cur, nl - cur);
    cur = nl + 1;
  }

  if (lines.empty()) {
    return trim_head_tail(text, max_chars);
  }

  size_t keep_from = lines.size();
  size_t kept_chars = 0;
  while (keep_from > 0) {
    const size_t next_kept = kept_chars + lines[keep_from - 1].size() + 1;
    const size_t next_omitted = keep_from - 1;
    const size_t next_marker_len =
        next_omitted > 0
            ? ("... (" + std::to_string(next_omitted) +
               " older Log lines omitted)\n")
                  .size()
            : 0;
    if (body_pos + next_marker_len + next_kept <= max_chars) {
      kept_chars = next_kept;
      --keep_from;
    } else {
      break;
    }
  }

  const std::string marker =
      keep_from > 0
          ? ("... (" + std::to_string(keep_from) +
             " older Log lines omitted)\n")
          : std::string();
  if (body_pos + marker.size() + kept_chars > max_chars) {
    return trim_head_tail(text, max_chars);
  }

  std::string out;
  out.reserve(body_pos + marker.size() + kept_chars);
  out.append(text, 0, body_pos);
  out.append(marker);
  for (size_t i = keep_from; i < lines.size(); ++i) {
    out.append(lines[i]);
    out.push_back('\n');
  }
  return out;
}

}  // namespace

std::string continuation_message(const std::string& summary,
                                 const std::string& handoff_path,
                                 const std::string& workspace, bool mid_turn) {
  std::string out = kSummaryMarker;
  out += handoff_path.empty() ? std::string(".") : " written to: " + handoff_path + ".";
  out += "\n\n";
  out += summary;
  // The task file is the durable thread state (Tasks / Systems / Log): give
  // the fresh context its current contents, as Claude Code re-attaches its
  // todo list after compacting.
  const auto notes = task_notes::resolve(workspace);
  if (notes.exists) {
    std::ifstream in(notes.path);
    std::string text((std::istreambuf_iterator<char>(in)),
                     std::istreambuf_iterator<char>());
    constexpr size_t kMaxTaskFileChars = 24000;
    if (!text.empty()) {
      if (!notes.task_dir.empty()) {
        out += "\n\nActive task folder: " + notes.task_dir +
               " (todo.md, artifacts/, notes/)";
      }
      out += "\n\nTask file " + notes.path + " (current contents";
      if (text.size() > kMaxTaskFileChars) {
        text = trim_task_file(text, kMaxTaskFileChars);
        out += ", truncated";
      }
      out += "):\n" + text;
    }
  }
  if (mid_turn) {
    out +=
        "\n\nThe earlier conversation was replaced by the summary above "
        "because the context grew large. Continue the in-progress task from "
        "where it left off without asking the user any further questions. "
        "Re-read any file before editing it; earlier tool output is no longer "
        "visible.";
  }
  return out;
}

GenerateResult run_summarizer(Client& client, const GenerateOptions& request) {
  // Same switch as the tool loop (QCODE_TOOL_STREAMING=0 forces blocking).
  const char* env = std::getenv("QCODE_TOOL_STREAMING");
  const bool streaming = !(env && std::string_view(env) == "0");
  if (!streaming || !client.supports_tool_streaming()) {
    return client.generate_text(request);
  }
  StreamOptions options;
  static_cast<GenerateOptions&>(options) = request;
  StreamResult stream;
  try {
    stream = client.stream_text(options);
  } catch (const std::exception& e) {
    return GenerateResult("Exception: " + std::string(e.what()));
  }
  StreamAccumulator summary;
  while (!stream.is_complete()) {
    auto event = stream.poll(std::chrono::milliseconds(250));
    if (!event) continue;
    summary.add(*event);
    if (event->is_error()) break;
  }
  return summary.take();
}

}  // namespace compaction
}  // namespace qcode
