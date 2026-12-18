#include "routes_internal.h"
#include "session_runtime.h"
#include "http_utils.h"
#include "workspace_fs.h"

#include <qcode/generation/agent_mode.h>
#include <qcode/core/in_process_bus.h>
#include <qcode/core/logger.h>
#include <qcode/config/provider_info.h>
#include <qcode/generation/generation_service.h>
#include <qcode/session/session_store.h>
#include <qcode/session/session_title.h>
#include <qcode/generation/turn_prefix.h>
#include <qcode/session/system_prompt.h>
#include <qcode/session/instructions.h>
#include <qcode/session/prompt_files.h>
#include <qcode/session/token_budget.h>
#include <qcode/tools/task_tool.h>

#include <nlohmann/json.hpp>

#include <qcode/tools/image_tool.h>
#include <qcode/vision/image_fit.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <unistd.h>
#include <limits>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

using namespace qcode::contract;

namespace qcode {
namespace server {

namespace {
nlohmann::json session_public_json(const qcode::session::SessionInfo& s) {
    // Modes come from the same row (no per-session lookup).
    std::string agent = s.agent_mode.empty()
                            ? ((s.id.rfind("ses_", 0) == 0) ? std::string(qcode::kAgentRoleSubagent)
                                                            : std::string(qcode::kDefaultAgentMode))
                            : qcode::normalize_agent_mode(s.agent_mode);
    return {
        {"id", s.id},
        {"title", s.title},
        {"workspace", s.workspace},
        {"provider", s.provider},
        {"model", s.model},
        {"agent_mode", agent},
        {"reasoning_mode", s.reasoning_mode},
        {"parent_session_id", s.parent_session_id}
    };
}

bool query_flag_true(const httplib::Request& req, const char* name) {
    if (!req.has_param(name)) return false;
    const std::string v = req.get_param_value(name);
    return v == "1" || v == "true" || v == "yes";
}

std::shared_ptr<GenSession> find_session(const std::string& sid) {
    std::lock_guard<std::mutex> lock(g_sessions_mutex);
    auto it = g_sessions.find(sid);
    return it == g_sessions.end() ? nullptr : it->second;
}

// Turn ids are unique across sessions and server restarts, so a client can
// tell late events of a turn it stopped from those of a later turn.
uint64_t next_turn_id() {
    static std::atomic<uint64_t> next{static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch()).count())};
    return ++next;
}

// Persisted history; with `limit`, only its first `limit` rows; with `tail`, only its last `tail` rows.
nlohmann::json session_messages_json(const std::string& sid,
                                     size_t limit = std::numeric_limits<size_t>::max(),
                                     size_t tail = std::numeric_limits<size_t>::max()) {
    auto rows = qcode::session::load_session_messages(sid);
    if (tail < rows.size()) {
        rows.erase(rows.begin(), rows.end() - tail);
    }
    if (rows.size() > limit) rows.resize(limit);
    nlohmann::json msgs = nlohmann::json::array();
    for (const auto& [sender, content] : rows) {
        msgs.push_back({{"role", sender}, {"content", content}});
    }
    return msgs;
}

// Stream turn `turn` of `session` as NDJSON, from event sequence `cursor` until
// the turn ends. `first` is written before any event. Every line carries
// `"turn": turn`. `stream` is the attach_stream() token taken with `cursor`;
// it keeps the events this stream still has to read. Streams only read: the
// turn runs and persists itself whether or not a client is attached.
void stream_turn(httplib::Response& res, std::shared_ptr<GenSession> session,
                 uint64_t turn, uint64_t cursor, std::shared_ptr<void> stream,
                 nlohmann::json first) {
    std::vector<std::shared_ptr<const std::string>> out{
        encode_stream_line(std::move(first), turn)};
    res.set_chunked_content_provider("application/x-ndjson; charset=utf-8",
        [session, turn, cursor, stream = std::move(stream), out = std::move(out),
         last_write = std::chrono::steady_clock::now()]
        (size_t /*offset*/, httplib::DataSink& sink) mutable -> bool
        {
            try {
                bool ended = false;
                {
                    std::unique_lock<std::mutex> lock(session->queue_mutex);
                    auto end = [&] { return session->events_base + session->events.size(); };
                    auto turn_over = [&] {
                        return !session->generating || session->active_turn != turn;
                    };
                    if (out.empty()) {
                        session->queue_cv.wait_for(lock, std::chrono::milliseconds(500), [&] {
                            return cursor < end() || turn_over();
                        });
                    }
                    cursor = std::max(cursor, session->events_base);
                    for (; cursor < end(); ++cursor) {
                        const auto& evt = session->events[cursor - session->events_base];
                        if (evt.turn == turn) out.push_back(evt.line);
                    }
                    // The turn queues all its events before it stops generating,
                    // so nothing can follow once this is seen under the lock.
                    ended = turn_over();
                    if (ended) {
                        nlohmann::json done = {
                            {"type", "generation.complete"},
                            {"session_id", session->id},
                            {"tool_call_count", session->tool_call_count.load()},
                            {"total_tool_time_ms", session->total_tool_time_ms.load()}
                        };
                        if (!session->error.empty()) done["error"] = session->error;
                        out.push_back(encode_stream_line(std::move(done), turn));
                    }
                }

                for (const auto& line : out) {
                    if (!sink.write(line->data(), line->size())) {
                        LOG_DEBUG("Client disconnected from session {} stream", session->id);
                        return false;
                    }
                    last_write = std::chrono::steady_clock::now();
                }
                out.clear();
                if (ended) {
                    sink.done();
                    return true;
                }

                // Idle: send a keepalive, which also notices a client that left.
                auto now = std::chrono::steady_clock::now();
                if (now - last_write >= std::chrono::milliseconds(2500)) {
                    nlohmann::json hb = {
                        {"type", "backend.heartbeat"},
                        {"session_id", session->id},
                        {"turn", turn}
                    };
                    std::string chunk = hb.dump() + "\n";
                    if (!sink.write(chunk.data(), chunk.size())) {
                        LOG_DEBUG("Client disconnected during heartbeat for session {}", session->id);
                        return false;
                    }
                    last_write = now;
                }
                return true;
            } catch (const std::exception& e) {
                LOG_ERROR("Chunked provider exception for session {}: {}", session->id, e.what());
                return false;
            } catch (...) {
                LOG_ERROR("Chunked provider unknown exception for session {}", session->id);
                return false;
            }
        }
    );
    res.set_header("Cache-Control", "no-cache, no-transform");
    res.set_header("Connection", "keep-alive");
    res.set_header("X-Accel-Buffering", "no");
}
}  // namespace

void shutdown_active_sessions() {
    std::lock_guard<std::mutex> lock(g_sessions_mutex);
    for (auto& [id, sess] : g_sessions) {
        if (sess) abort_turn(*sess);
    }
}


ResolvedModel resolve_provider_model(const std::vector<qcode::ProviderInfo>& providers,
                                     const std::string& provider,
                                     const std::string& model,
                                     httplib::Response& res) {
    ResolvedModel out;
    for (const auto& p : providers) {
        if (provider.empty() || p.id == provider || p.name == provider) {
            out.provider = &p;
            break;
        }
    }
    if (!out.provider) {
        nlohmann::json ids = nlohmann::json::array();
        for (const auto& p : providers) ids.push_back(p.id);
        res.status = 400;
        res.set_content(nlohmann::json({
            {"error", "provider '" + provider + "' is not configured"},
            {"providers", ids}
        }).dump(), "application/json");
        return out;
    }
    for (const auto& m : out.provider->models) {
        if (m.id == model || m.name == model) {
            out.model = &m;
            break;
        }
    }
    if (!out.model && !out.provider->models.empty()) {
        // An empty model means the caller did not pick one: default to the
        // provider's first model. A *named* model that is not in the catalog
        // is an error, not a licence to answer with someone else's model --
        // silently substituting wrongs the answer and breaks the prompt-cache
        // prefix, so report the mismatch with the ids we do have.
        if (model.empty()) {
            out.model = &out.provider->models.front();
        } else {
            nlohmann::json ids = nlohmann::json::array();
            for (const auto& m : out.provider->models) ids.push_back(m.id);
            res.status = 400;
            res.set_content(nlohmann::json({
                {"error", "model '" + model + "' is not configured for provider '" +
                              out.provider->id + "'"},
                {"provider", out.provider->id},
                {"models", ids}
            }).dump(), "application/json");
        }
    }
    return out;
}

// ── Non-image file uploads: POST /session/:id/upload ──
namespace {

constexpr std::uintmax_t kMaxUploadBytes = 25 * 1024 * 1024;
constexpr size_t kMaxUploadNameBytes = 200;

// Cuts `s` to at most `max_bytes` without splitting a UTF-8 sequence.
void truncate_utf8(std::string& s, size_t max_bytes) {
    if (s.size() <= max_bytes) return;
    size_t cut = max_bytes;
    while (cut > 0 && (static_cast<unsigned char>(s[cut]) & 0xC0) == 0x80) --cut;
    s.resize(cut);
}

// Basename only, no control characters, no leading dot, at most 200 bytes.
// Empty becomes "upload". Returns false for "." and "..".
bool sanitize_upload_name(const std::string& raw, std::string& out) {
    std::string name = raw.substr(raw.find_last_of("/\\") + 1);
    if (name == "." || name == "..") return false;
    std::string clean;
    for (char c : name) {
        if (static_cast<unsigned char>(c) < 0x20 || c == 0x7f) continue;
        clean.push_back(c);
    }
    const size_t lead = clean.find_first_not_of('.');
    clean = lead == std::string::npos ? std::string() : clean.substr(lead);
    truncate_utf8(clean, kMaxUploadNameBytes);
    out = clean.empty() ? std::string("upload") : clean;
    return true;
}

// "report.pdf" with n = 2 -> "report-2.pdf"; the suffix is kept within 200 bytes.
std::string numbered_upload_name(const std::string& name, int n) {
    const size_t dot = name.rfind('.');
    const std::string ext = dot == std::string::npos ? std::string() : name.substr(dot);
    std::string stem = dot == std::string::npos ? name : name.substr(0, dot);
    const std::string suffix = "-" + std::to_string(n);
    truncate_utf8(stem, kMaxUploadNameBytes - suffix.size() - ext.size());
    return stem + suffix + ext;
}

// Content-Type without parameters, trimmed and lower-cased; octet-stream when absent.
std::string upload_mime_type(const httplib::Request& req) {
    std::string mime = req.get_header_value("Content-Type");
    mime = mime.substr(0, mime.find(';'));
    const size_t first = mime.find_first_not_of(" \t");
    mime = first == std::string::npos ? std::string()
                                      : mime.substr(first, mime.find_last_not_of(" \t") - first + 1);
    for (auto& c : mime) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return mime.empty() ? std::string("application/octet-stream") : mime;
}

}  // namespace

void register_session_routes(
    httplib::Server& svr,
    std::shared_ptr<qcode::bus::BusRuntime> bus,
    std::shared_ptr<std::vector<qcode::ProviderInfo>> providers_list,
    const ServerSetupOptions& options) {
    std::string default_workspace = options.default_workspace;

    // Deliver bus events on the publishing thread, so turns are persisted and
    // streams woken immediately, whether or not an HTTP client is attached.
    if (bus) {
        bus->set_wake_callback([weak = std::weak_ptr<qcode::bus::BusRuntime>(bus)] {
            if (auto b = weak.lock()) deliver_bus_events(*b);
        });
    }

auto handle_generate = [bus, providers_list, default_workspace](const std::string& session_id, const std::string& req_body, httplib::Response& res) {
    ScopedSessionLog scoped_session_log(session_id);
    // Parse request body
    nlohmann::json body;
    if (!parse_object_body(req_body, res, body)) return;
    if (!check_fields(body, res, {{"text", FieldType::String}, {"resume", FieldType::Boolean},
                                  {"provider", FieldType::String}, {"model", FieldType::String},
                                  {"system_prompt", FieldType::String},
                                  {"reasoning_mode", FieldType::String}, {"agent_mode", FieldType::String},
                                  {"attachments", FieldType::Array}})) return;
    // Generating on an unknown session must not run a turn: with no session
    // row every message insert fails (FK) and the model call is still paid for.
    // Sessions are created first (POST /sessions), so no caller relies on lazy rows.
    if (!qcode::session::session_exists(session_id)) {
        send_error(res, 404, "session not found");
        return;
    }

    const bool is_resume = body.value("resume", false);
    std::string text = body.value("text", "");
    // Attachments can carry the message on their own (images, or a file
    // already uploaded and referenced by path).
    const bool has_attachments = body.contains("attachments") && body["attachments"].is_array() &&
                                 !body["attachments"].empty();
    if (text.empty() && !is_resume && !has_attachments) {
        res.status = 400;
        res.set_content(R"({"error":"'text' field is required"})", "application/json");
        return;
    }

    if (is_resume) {
        // Reattach to the running turn (reload, dropped stream, other tab).
        // The event cursor, unsaved text and persisted row count are taken
        // under the lock turn rows are written under. History is loaded after
        // it and cut to that count: later rows arrive as events, so nothing
        // is missed or repeated, and the turn is not stalled by the load.
        auto session = find_session(session_id);
        uint64_t turn = 0;
        uint64_t cursor = 0;
        std::shared_ptr<void> stream;
        size_t rows = 0;
        nlohmann::json snapshot;
        if (session) {
            std::lock_guard<std::mutex> lock(session->queue_mutex);
            if (session->generating) {
                turn = session->active_turn;
                cursor = session->events_base + session->events.size();
                stream = attach_stream(session);
                if (auto info = qcode::session::get_session_info(session_id)) {
                    rows = static_cast<size_t>(info->message_count);
                }
                snapshot = {
                    {"type", "session.snapshot"},
                    {"session_id", session_id},
                    {"reasoning_text", session->reasoning_text},
                    {"assistant_text", session->assistant_text},
                    // Server truth for prompts still waiting for the turn; lets a
                    // client that missed backend.user.message.injected drop them.
                    {"queued_prompts", session->pending_prompts}
                };
            }
        }
        if (turn == 0) {
            nlohmann::json done = {{"type", "generation.complete"}, {"session_id", session_id}};
            res.set_content(done.dump() + "\n", "application/x-ndjson; charset=utf-8");
            return;
        }
        snapshot["messages"] = session_messages_json(session_id, rows);
        stream_turn(res, session, turn, cursor, std::move(stream), std::move(snapshot));
        return;
    }

    // body.value() only uses the default when the key is absent. An explicit
    // empty string from the WebUI must still fall back to a real provider.
    std::string provider = body.value("provider", "");
    std::string model = body.value("model", "");
    if (provider.empty() || model.empty()) {
        auto [stored_p, stored_m] = qcode::session::get_session_provider_model(session_id);
        if (provider.empty() && !stored_p.empty()) provider = stored_p;
        if (model.empty() && !stored_m.empty()) model = stored_m;
    }
    const auto resolved = resolve_provider_model(*providers_list, provider, model, res);
    if (!resolved.provider || !resolved.model) return;
    provider = resolved.provider->id;
    model = resolved.model->id;
    const bool vision_supported = resolved.model && resolved.model->vision;
    std::string system_prompt;
    if (body.contains("system_prompt") && body["system_prompt"].is_string() &&
        !body["system_prompt"].get<std::string>().empty()) {
        system_prompt = body["system_prompt"].get<std::string>();
    }

    std::string reasoning_mode = body.value("reasoning_mode", "off");
    std::string agent_mode = body.value("agent_mode", "");
    if (agent_mode.empty()) {
        auto modes = qcode::session::get_session_modes(session_id);
        agent_mode = modes.first;
    }
    if (agent_mode.empty()) {
        agent_mode = (session_id.rfind("ses_", 0) == 0) ? std::string(qcode::kAgentRoleSubagent)
                                                        : std::string(qcode::kDefaultAgentMode);
    }
    agent_mode = qcode::normalize_agent_mode(agent_mode);
    // Resolve workspace first: the prompt carries its instruction files.
    std::string ws = qcode::session::get_session_workspace(session_id);
    if (ws.empty()) {
        ws = default_workspace;
    }
    if (system_prompt.empty()) {
        system_prompt = agent_mode == qcode::kAgentRoleSubagent
                            ? qcode::SystemPrompt::build_default(
                                  qcode::ToolConfig::subagent(vision_supported), ws)
                            : qcode::SystemPrompt::build_for_mode(agent_mode, vision_supported, ws);
    }

    std::shared_ptr<GenSession> session;
    {
        std::lock_guard<std::mutex> lock(g_sessions_mutex);
        auto& slot = g_sessions[session_id];
        if (!slot) {
            slot = std::make_shared<GenSession>();
            slot->id = session_id;
            slot->subs = std::make_shared<std::vector<qcode::bus::Subscription>>(
                subscribe_session(*bus, slot));
        }
        session = slot;
    }

    // ── Optional image attachments ──
    // body.attachments = [{mime_type?, data|path, description?}] become
    // ImageContentPart on the user message; each provider's request builder
    // converts them to its own image format (image_url / input_image,
    // Anthropic image block, Gemini inlineData).
    std::vector<qcode::ImageContentPart> image_attachments;
    if (body.contains("attachments") && body["attachments"].is_array()) {
        constexpr size_t kMaxDecodedBytes = 10 * 1024 * 1024;
        auto attachment_error = [&](const std::string& msg) {
            res.status = 400;
            nlohmann::json err_j;
            err_j["error"] = msg;
            res.set_content(err_j.dump(), "application/json");
        };
        for (const auto& att : body["attachments"]) {
            if (!att.is_object()) {
                attachment_error("attachment must be an object");
                return;
            }
            std::string data_b64 = att.value("data", "");
            const std::string att_path = att.value("path", "");
            std::string mime = att.value("mime_type", "");
            const std::string desc = att.value("description", "");
            if (data_b64.empty() && att_path.empty()) {
                attachment_error("attachment needs 'data' (base64) or 'path'");
                return;
            }
            if (!att_path.empty()) {
                // Same loader and limits as the agent's `image` tool.
                try {
                    qcode::ToolExecutionContext ctx;
                    ctx.workspace = ws;
                    const auto img = qcode::ImageTool::execute(
                        nlohmann::json{{"path", att_path}}, ctx);
                    mime = img["mime_type"].get<std::string>();
                    data_b64 = img["data"].get<std::string>();
                } catch (const std::exception& e) {
                    attachment_error(std::string("attachment: ") + e.what());
                    return;
                }
            } else {
                // Estimate decoded size from the base64 length.
                if (data_b64.size() / 4 * 3 > kMaxDecodedBytes) {
                    attachment_error("attachment too large (max 10 MiB)");
                    return;
                }
                if (mime.empty()) {
                    attachment_error(
                        "attachment 'mime_type' is required with raw 'data'");
                    return;
                }
            }
            if (mime.rfind("image/", 0) != 0) {
                attachment_error("unsupported attachment media type: " + mime);
                return;
            }
            // Store the attachment at the size providers accept: the history
            // (and its images) is resent every turn, so an oversized original
            // is both a later 400 and permanent bytes in SQLite. Paths above
            // already come back fitted from ImageTool.
            if (auto fitted = qcode::fit_image_to_provider_limits(data_b64, mime)) {
                data_b64 = std::move(fitted->data);
                mime = std::move(fitted->mime_type);
            }
            image_attachments.emplace_back(data_b64, mime, desc);
        }
    }

    // Plain-text rows stay legacy-compatible; with attachments, persist an
    // envelope so reloads keep the images.
    std::string user_row = text;
    if (!image_attachments.empty()) {
        nlohmann::json env{{"text", text}, {"images", nlohmann::json::array()}};
        for (const auto& img : image_attachments) {
            nlohmann::json ji{{"mime_type", img.mime_type},
                              {"data", img.data}};
            if (!img.description.empty()) ji["description"] = img.description;
            env["images"].push_back(std::move(ji));
        }
        user_row = env.dump();
    }

    uint64_t turn_id = 0;
    uint64_t cursor = 0;
    std::shared_ptr<void> stream;
    {
        std::unique_lock<std::mutex> lock(session->queue_mutex);
        // A stopped turn is still winding down: let it end so this prompt
        // starts a new turn instead of continuing the stopped one.
        session->queue_cv.wait_for(lock, std::chrono::seconds(10), [&] {
            return !session->generating || !session->abort_flag->load();
        });
        if (session->generating && session->abort_flag->load()) {
            res.status = 409;
            res.set_content(R"({"error":"the stopped turn is still ending; try again"})", "application/json");
            return;
        }
        if (session->generating) {
            // Steer the running turn: its next model request takes the prompt.
            if (!image_attachments.empty()) {
                res.status = 409;
                res.set_content(R"({"error":"attachments cannot be sent while a turn is running"})", "application/json");
                return;
            }
            session->pending_prompts.push_back(text);
            res.status = 202;
            res.set_content(nlohmann::json({
                {"queued", true},
                {"turn", session->active_turn.load()}
            }).dump(), "application/json");
            return;
        }
        turn_id = next_turn_id();
        session->active_turn = turn_id;
        session->generating = true;
        session->abort_flag = std::make_shared<std::atomic<bool>>(false);
        session->tool_call_count = 0;
        session->total_tool_time_ms = 0;
        session->error.clear();
        session->assistant_text.clear();
        session->reasoning_text.clear();
        session->reasoning_signature.clear();
        cursor = session->events_base + session->events.size();
        stream = attach_stream(session);
        qcode::session::save_message(session->id, "User", user_row);
    }
    // Auto-title a session that still has its default title using its own model.
    qcode::session_title::maybe_generate_async(
        providers_list, session->id, text,
        [bus](const std::string& sid, const std::string& title) {
            bus->publish<qcode::contract::SessionTitleChanged>({.session_id = sid, .title = title});
        });
    qcode::session::set_session_provider_model(session->id, provider, model);
    // /compact replays the turn's variant (thinking settings are part of the
    // cached prefix), and the WebUI restores both modes per session.
    qcode::session::set_session_modes(session->id, agent_mode, reasoning_mode);
    // Same transform /compact replays (turn_prefix.h).
    qcode::Messages messages = qcode::prepare_turn_history(
        qcode::session::load_session_history_parsed(session->id),
        /*drop_system_notes=*/false);

    // The turn runs on its own thread and persists itself; streams only read.
    std::thread([bus, session, provider, model, system_prompt, ws, reasoning_mode,
                 agent_mode, messages = std::move(messages)]() mutable {
        // Route this worker's logs to the session's own file.
        qcode::logger::set_thread_session_id(session->id);
        qcode::logger::set_thread_name("gen:" + session->id.substr(0, 8));
        for (;;) {
            std::shared_ptr<std::atomic<bool>> abort_flag;
            {
                std::lock_guard<std::mutex> lock(session->queue_mutex);
                abort_flag = session->abort_flag;
            }
            qcode::GenerationContext ctx{
                .session_id = session->id,
                .reasoning_mode = reasoning_mode,
                .agent_mode = agent_mode,
                .workspace = ws,
                .abort_flag = abort_flag,
                .has_queued_work = [session] {
                    std::lock_guard<std::mutex> lock(session->queue_mutex);
                    return !session->pending_prompts.empty();
                },
                .take_queued_prompts = [session, abort_flag] {
                    std::lock_guard<std::mutex> lock(session->queue_mutex);
                    if (abort_flag->load()) return std::vector<std::string>{};
                    return std::exchange(session->pending_prompts, {});
                }
            };
            try {
                g_backend->run_generation(provider, model, system_prompt, messages, true, ctx);
            } catch (const std::exception& e) {
                LOG_ERROR("Generation error: {}", e.what());
                std::lock_guard<std::mutex> lock(session->queue_mutex);
                session->error = e.what();
            } catch (...) {
                LOG_ERROR("Unknown error during generation");
                std::lock_guard<std::mutex> lock(session->queue_mutex);
                session->error = "Unknown error during generation";
            }

            // Every event of the run is now persisted and queued for streams.
            deliver_bus_events(*bus);
            std::string next;
            {
                std::lock_guard<std::mutex> lock(session->queue_mutex);
                flush_turn_text(*session);
                for (const auto& prompt : std::exchange(session->pending_prompts, {})) {
                    if (!next.empty()) next += "\n\n";
                    next += prompt;
                }
                if (next.empty()) {
                    session->generating = false;
                    trim_events(*session);
                    session->queue_cv.notify_all();
                    return;
                }
                // Prompts that came too late for this run continue the turn.
                session->error.clear();
                session->abort_flag = std::make_shared<std::atomic<bool>>(false);
            }
            bus->publish<UserMessageInjected>({.session_id = session->id, .text = next});
            deliver_bus_events(*bus);
            messages = qcode::prepare_turn_history(
                qcode::session::load_session_history_parsed(session->id),
                /*drop_system_notes=*/false);
        }
    }).detach();

    nlohmann::json started = {{"type", "session.started"}, {"session_id", session->id}};
    stream_turn(res, session, turn_id, cursor, std::move(stream), std::move(started));
};

// ── Generate response (Deprecated generic fallback) ──
svr.Post("/generate", [handle_generate](const httplib::Request& req, httplib::Response& res) {
    nlohmann::json body;
    if (!parse_object_body(req.body, res, body)) return;
    if (!check_fields(body, res, {{"session_id", FieldType::String}})) return;
    std::string session_id = body.value("session_id", "");
    if (session_id.empty()) {
        res.status = 400;
        res.set_content(R"({"error":"'session_id' field is required"})", "application/json");
        return;
    }
    handle_generate(session_id, req.body, res);
});

// ── Generate response for specific session ──
svr.Post("/session/([^/]+)/generate", [handle_generate](const httplib::Request& req, httplib::Response& res) {
    std::string session_id = url_decode(req.matches[1]);
    handle_generate(session_id, req.body, res);
});

// ── Non-image file upload into <workspace>/uploads/ ──
// Body is the raw file; Content-Type is its mime type. Images go as generate
// attachments instead, so they are refused here.
svr.Post("/session/([^/]+)/upload", [default_workspace](const httplib::Request& req, httplib::Response& res,
                                                       const httplib::ContentReader& content_reader) {
    namespace fs = std::filesystem;
    const std::string session_id = url_decode(req.matches[1]);
    if (!qcode::session::is_valid_session_id(session_id)) {
        send_error(res, 400, "invalid session_id");
        return;
    }
    if (!qcode::session::session_exists(session_id)) {
        send_error(res, 404, "session not found");
        return;
    }
    if (!req.has_param("name")) {
        send_error(res, 400, "name required");
        return;
    }
    std::string name;
    if (!sanitize_upload_name(req.get_param_value("name"), name)) {
        send_error(res, 400, "invalid name");
        return;
    }
    const std::string mime = upload_mime_type(req);
    if (mime.rfind("image/", 0) == 0) {
        send_error(res, 415, "send images as attachments on /generate");
        return;
    }
    // Reject an oversized body up front. It is drained (discarded, not stored,
    // bounded at twice the cap) so the client reads the 413 instead of a reset.
    if (req.has_header("Content-Length") && req.get_header_value_u64("Content-Length") > kMaxUploadBytes) {
        uint64_t drained = 0;
        content_reader([&](const char*, size_t len) {
            drained += len;
            return drained <= 2 * kMaxUploadBytes;
        });
        send_error(res, 413, "file too large (max 25 MiB)");
        return;
    }

    std::string ws = qcode::session::get_session_workspace(session_id);
    if (ws.empty()) {
        ws = default_workspace;
    }
    std::error_code ec;
    if (!fs::is_directory(ws, ec)) {
        send_error(res, 404, "workspace not found");
        return;
    }
    std::string dir_abs, dir_rel;
    if (const std::string err = resolve_workspace_path(ws, "uploads", dir_abs, dir_rel); !err.empty()) {
        send_error(res, 400, err);
        return;
    }
    fs::create_directories(dir_abs, ec);
    if (ec) {
        send_error(res, 500, "write failed");
        return;
    }

    // Stream the body into a temp file next to the target, enforcing the cap
    // while reading so a chunked upload cannot grow memory or disk without limit.
    static std::atomic<uint64_t> upload_counter{0};
    const fs::path tmp = fs::path(dir_abs) / (".upload-" + std::to_string(getpid()) + "-" +
                                              std::to_string(upload_counter++) + ".tmp");
    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
    if (!out) {
        send_error(res, 500, "write failed");
        return;
    }
    uint64_t total = 0;
    bool too_large = false;
    bool write_failed = false;
    const bool received = content_reader([&](const char* data, size_t len) {
        total += len;
        if (total > kMaxUploadBytes) {
            too_large = true;
            return false;
        }
        if (!out.write(data, static_cast<std::streamsize>(len))) {
            write_failed = true;
            return false;
        }
        return true;
    });
    out.close();
    if (too_large) {
        fs::remove(tmp, ec);
        send_error(res, 413, "file too large (max 25 MiB)");
        return;
    }
    if (write_failed || out.fail()) {
        fs::remove(tmp, ec);
        send_error(res, 500, "write failed");
        return;
    }
    if (!received) {
        fs::remove(tmp, ec);
        send_error(res, 400, "upload interrupted");
        return;
    }

    // Keep the name when free; otherwise name-2.ext, name-3.ext, ...
    // A symlink at the target is refused, never followed or replaced.
    std::string final_name;
    for (int n = 1; n <= 10000 && final_name.empty(); ++n) {
        const std::string candidate = n == 1 ? name : numbered_upload_name(name, n);
        const fs::path target = fs::path(dir_abs) / candidate;
        const auto st = fs::symlink_status(target, ec);
        if (fs::is_symlink(st)) {
            fs::remove(tmp, ec);
            send_error(res, 400, "target is a symlink");
            return;
        }
        if (st.type() == fs::file_type::none) {
            fs::remove(tmp, ec);
            send_error(res, 500, "write failed");
            return;
        }
        if (st.type() != fs::file_type::not_found) continue;
        std::string abs, rel;
        if (!resolve_workspace_path(ws, "uploads/" + candidate, abs, rel).empty()) {
            fs::remove(tmp, ec);
            send_error(res, 400, "invalid name");
            return;
        }
        fs::rename(tmp, target, ec);
        if (ec) {
            fs::remove(tmp, ec);
            send_error(res, 500, "write failed");
            return;
        }
        final_name = candidate;
    }
    if (final_name.empty()) {
        fs::remove(tmp, ec);
        send_error(res, 500, "no free file name");
        return;
    }

    nlohmann::json j{{"kind", "file"},
                     {"name", final_name},
                     {"path", "uploads/" + final_name},
                     {"size", total},
                     {"mime_type", mime}};
    res.set_content(j.dump(), "application/json");
});

// ── List sessions ──
svr.Get("/sessions", [](const httplib::Request& req, httplib::Response& res) {
    std::string parent_sid = req.has_param("parent_session_id") ? req.get_param_value("parent_session_id") : "";
    auto list = qcode::session::list_sessions_full(query_flag_true(req, "include_subagents"), parent_sid);
    nlohmann::json j = nlohmann::json::array();
    for (const auto& s : list) {
        j.push_back(session_public_json(s));
    }
    res.set_content(j.dump(2), "application/json");
});

// ── Live delegated child sessions (TaskTool registry) ──
svr.Get("/tasks", [](const httplib::Request& req, httplib::Response& res) {
    std::string parent_sid = req.has_param("parent_session_id")
                                 ? req.get_param_value("parent_session_id")
                                 : (req.has_param("session_id") ? req.get_param_value("session_id") : "");
    res.set_content(qcode::TaskTool::list_tasks(parent_sid).dump(2), "application/json");
});

// ── Stop a running background subagent (the web Stop button; the TUI's k) ──
svr.Post("/tasks/([^/]+)/kill", [](const httplib::Request& req, httplib::Response& res) {
    const std::string task_id = url_decode(req.matches[1]);
    const bool stopped = qcode::TaskTool::kill_task(task_id);
    nlohmann::json j = {{"task_id", task_id}, {"stopping", stopped}};
    if (!stopped) {
        res.status = 409;
        j["error"] = "task " + task_id + " is not a running background subagent";
    }
    res.set_content(j.dump(), "application/json");
});

// ── Create session ──
svr.Post("/sessions", [default_workspace, providers_list](const httplib::Request& req, httplib::Response& res) {
    nlohmann::json body;
    if (!parse_object_body(req.body, res, body)) return;
    if (!check_fields(body, res, {{"provider", FieldType::String}, {"model", FieldType::String},
                                  {"workspace", FieldType::String}, {"title", FieldType::String},
                                  {"custom_id", FieldType::String}, {"agent_mode", FieldType::String}})) return;
    std::string provider = body.value("provider", "");
    std::string model = body.value("model", "");
    std::string workspace = body.value("workspace", "");
    if (workspace.empty()) {
        workspace = default_workspace;
    }
    if (!workspace.empty()) {
        std::filesystem::path ws_path(expand_tilde(workspace));
        ws_path = ws_path.lexically_normal();
        workspace = ws_path.string();
        while (workspace.size() > 1 && workspace.back() == '/') workspace.pop_back();
    }
    std::string custom_id = body.value("title", "");
    if (custom_id.empty()) {
        custom_id = body.value("custom_id", "");
    }
    if (provider.empty() || model.empty()) {
        res.status = 400;
        res.set_content(R"({"error":"provider and model required"})", "application/json");
        return;
    }
    // Reject a provider/model pair the catalog does not know here, so a session
    // is never stored with a model that cannot be served. Without this the row
    // keeps the bogus id and every later turn silently answers with the
    // provider's first model instead (see resolve_provider_model).
    const auto resolved = resolve_provider_model(*providers_list, provider, model, res);
    if (!resolved.provider || !resolved.model) return;
    std::string agent_mode = body.value("agent_mode", "");
    auto id = qcode::session::create_new_session(provider, model, workspace, custom_id);
    if (!agent_mode.empty()) {
        qcode::session::set_session_modes(id, qcode::normalize_agent_mode(agent_mode), "");
    }
    std::string title = qcode::session::get_session_title(id);
    if (title.empty()) {
        title = custom_id.empty() ? ("Session - " + model) : custom_id;
    }
    res.set_content(nlohmann::json({{"id", id}, {"workspace", workspace}, {"title", title}}).dump(), "application/json");
});

// ── Rename session ──
svr.Post("/rename", [](const httplib::Request& req, httplib::Response& res) {
    nlohmann::json body;
    if (!parse_object_body(req.body, res, body)) return;
    if (!check_fields(body, res, {{"session_id", FieldType::String}, {"title", FieldType::String},
                                  {"workspace", FieldType::String}})) return;
    std::string session_id = body.value("session_id", "");
    std::string new_title = body.value("title", "");
    std::string new_workspace = body.value("workspace", "");
    auto trim = [](std::string s) {
        const auto b = s.find_first_not_of(" \t\r\n");
        if (b == std::string::npos) return std::string();
        const auto e = s.find_last_not_of(" \t\r\n");
        return s.substr(b, e - b + 1);
    };
    new_workspace = trim(new_workspace);
    if (session_id.empty() || !qcode::session::is_valid_session_id(session_id)) {
        res.status = 400;
        res.set_content(R"({"error":"invalid session_id"})", "application/json");
        return;
    }
    if (new_title.empty() && new_workspace.empty()) {
        res.status = 400;
        res.set_content(R"({"error":"title or workspace is required"})", "application/json");
        return;
    }
    if (!new_workspace.empty()) {
        if (!qcode::session::session_exists(session_id)) {
            send_error(res, 404, "session not found");
            return;
        }
        namespace fs = std::filesystem;
        fs::path ws_path(expand_tilde(new_workspace));
        if (!ws_path.is_absolute()) {
            send_error(res, 400, "workspace must be an absolute path");
            return;
        }
        ws_path = ws_path.lexically_normal();
        std::string ws = ws_path.string();
        while (ws.size() > 1 && ws.back() == '/') ws.pop_back();
        std::error_code ec;
        if (!fs::is_directory(ws, ec)) {
            send_error(res, 400, "workspace not found: " + ws);
            return;
        }
        if (ws != qcode::session::get_session_workspace(session_id)) {
            if (auto live = find_session(session_id)) {
                std::lock_guard<std::mutex> lock(live->queue_mutex);
                if (live->generating) {
                    send_error(res, 409, "cannot change workspace while a turn is running");
                    return;
                }
            }
            qcode::session::set_session_workspace(session_id, ws);
        }
    }
    if (!new_title.empty()) qcode::session::rename_session(session_id, new_title);
    res.set_content(nlohmann::json({
        {"ok", true},
        {"id", session_id},
        {"title", qcode::session::get_session_title(session_id)},
        {"workspace", qcode::session::get_session_workspace(session_id)}
    }).dump(), "application/json");
});

// ── Cancel session generation ──
// Waits briefly for the turn to end, so a client refreshing right after Stop
// already sees the session idle.
auto cancel_session = [](const std::string& session_id, httplib::Response& res) {
    auto session = find_session(session_id);
    if (!session) {
        // A stored session with no live turn is simply idle: nothing to stop.
        if (!qcode::session::session_exists(session_id)) {
            res.status = 404;
            res.set_content(R"({"error":"session not found"})", "application/json");
            return;
        }
        res.set_content(R"({"status":"cancelled"})", "application/json");
        return;
    }
    abort_turn(*session);
    // Background subagents outlive their turn by design, but a cancel stops them too.
    qcode::TaskTool::abort_team(session_id);
    {
        std::unique_lock<std::mutex> lock(session->queue_mutex);
        session->queue_cv.wait_for(lock, std::chrono::seconds(3),
                                   [&] { return !session->generating; });
    }
    res.set_content(R"({"status":"cancelled"})", "application/json");
};

svr.Post("/session/cancel", [cancel_session](const httplib::Request& req, httplib::Response& res) {
    nlohmann::json body;
    if (!parse_object_body(req.body, res, body)) return;
    if (!check_fields(body, res, {{"session_id", FieldType::String}})) return;
    std::string session_id = body.value("session_id", "");
    if (session_id.empty()) {
        res.status = 400;
        res.set_content(R"({"error":"session_id is required"})", "application/json");
        return;
    }
    cancel_session(session_id, res);
});

svr.Post("/session/([^/]+)/cancel", [cancel_session](const httplib::Request& req, httplib::Response& res) {
    cancel_session(url_decode(req.matches[1]), res);
});

svr.Post("/session/([^/]+)/abort", [cancel_session](const httplib::Request& req, httplib::Response& res) {
    cancel_session(url_decode(req.matches[1]), res);
});

// ── Withdraw prompts the running turn has not taken yet ──
// Body {"text": "..."} drops that prompt; an empty body drops all of them.
svr.Delete("/session/([^/]+)/queue", [](const httplib::Request& req, httplib::Response& res) {
    nlohmann::json body;
    if (!parse_object_body(req.body, res, body, /*allow_empty=*/true)) return;
    if (!check_fields(body, res, {{"text", FieldType::String}})) return;
    std::string text = body.value("text", "");
    size_t removed = 0;
    if (auto session = find_session(url_decode(req.matches[1]))) {
        std::lock_guard<std::mutex> lock(session->queue_mutex);
        auto& queue = session->pending_prompts;
        const size_t before = queue.size();
        if (text.empty()) {
            queue.clear();
        } else {
            queue.erase(std::remove(queue.begin(), queue.end(), text), queue.end());
        }
        removed = before - queue.size();
    }
    res.set_content(nlohmann::json({{"removed", removed}}).dump(), "application/json");
});


// `?messages=0` leaves out the history (clients that only need the id).
svr.Get("/session/last", [](const httplib::Request& req, httplib::Response& res) {
    std::string sid = qcode::session::get_last_active_session();
    if (sid.empty()) {
        res.set_content(R"({"id":""})", "application/json");
        return;
    }
    nlohmann::json info = {{"id", sid}};
    if (auto s = qcode::session::get_session_info(sid)) info = session_public_json(*s);
    const std::string with_messages = req.get_param_value("messages");
    if (with_messages != "0" && with_messages != "false") {
        info["messages"] = session_messages_json(sid);
    }
    res.set_content(info.dump(2), "application/json");
});

// ── The exact system prompt a turn of this session would send ──
// Registered before the generic `/session/{id}` GET. The prompt is what
// generate builds for the stored mode (no client-supplied override here), plus
// the user/project instruction files; `turn_prefix` is the per-turn text
// turn_prefix.cpp appends (orchestrator reminder + catalog; empty elsewhere).
svr.Get("/session/([^/]+)/system-prompt", [providers_list, default_workspace](
                                                const httplib::Request& req,
                                                httplib::Response& res) {
    const std::string sid = url_decode(req.matches[1]);
    const auto info = qcode::session::get_session_info(sid);
    if (!info) {
        res.status = 404;
        res.set_content(R"({"error":"session not found"})", "application/json");
        return;
    }

    std::string agent_mode = qcode::session::get_session_modes(sid).first;
    if (agent_mode.empty()) {
        agent_mode = (sid.rfind("ses_", 0) == 0) ? std::string(qcode::kAgentRoleSubagent)
                                                 : std::string(qcode::kDefaultAgentMode);
    }
    agent_mode = qcode::normalize_agent_mode(agent_mode);
    const bool is_subagent = agent_mode == qcode::kAgentRoleSubagent;

    std::string workspace = info->workspace;
    if (workspace.empty()) workspace = default_workspace;

    // Same vision flag generate derives from the session's provider/model.
    bool vision = false;
    if (providers_list) {
        for (const auto& provider : *providers_list) {
            if (provider.id != info->provider && provider.name != info->provider) continue;
            for (const auto& model : provider.models) {
                if (model.id == info->model || model.name == info->model) {
                    vision = model.vision;
                    break;
                }
            }
            break;
        }
    }

    const std::string system_prompt =
        is_subagent
            ? qcode::SystemPrompt::build_default(
                  qcode::ToolConfig::subagent(vision), workspace)
            : qcode::SystemPrompt::build_for_mode(agent_mode, vision, workspace);

    std::string turn_prefix;
    if (providers_list) {
        turn_prefix = qcode::build_turn_system_prompt(
            std::string(), is_subagent, *providers_list, info->provider, info->model,
            agent_mode, workspace);  // same env block the real turn appends
    }

    // Which built-in prompt parts the assembled prompt uses, and whether each
    // came from the embedded default or a runtime override file.
    nlohmann::json prompt_parts = nlohmann::json::array();
    auto add_prompt_part = [&prompt_parts](const std::string& name) {
        const qcode::PromptPart part = qcode::load_prompt(name);
        prompt_parts.push_back({{"name", part.name},
                                {"source", part.source},
                                {"approx_tokens", qcode::estimate_system_tokens(part.text)}});
    };
    const bool is_orchestrator =
        !is_subagent && qcode::normalize_agent_mode(agent_mode) == qcode::kAgentModeOrchestrator;
    if (is_subagent) {
        add_prompt_part("subagent");
    } else if (qcode::normalize_agent_mode(agent_mode) == qcode::kAgentModeNormal) {
        add_prompt_part("normal");
    } else {
        add_prompt_part("orchestrator");
    }
    add_prompt_part("core-rules");  // shared by every mode
    if (is_subagent) add_prompt_part("subagent-rules");
    if (is_orchestrator && providers_list) add_prompt_part("orchestrator-reminder");

    nlohmann::json instructions = nlohmann::json::array();
    for (const auto& file : qcode::load_instructions(workspace)) {
        instructions.push_back({{"path", file.path},
                                {"scope", file.scope},
                                {"bytes", file.bytes},
                                {"truncated", file.truncated},
                                {"approx_tokens", qcode::estimate_system_tokens(file.content)}});
    }

    nlohmann::json out = {
        {"session_id", sid},
        {"agent_mode", agent_mode},
        {"workspace", workspace},
        {"system_prompt", system_prompt},
        {"approx_tokens_total", qcode::estimate_system_tokens(system_prompt) +
                                    qcode::estimate_system_tokens(turn_prefix)},
        {"turn_prefix", turn_prefix},
        {"prompt_parts", prompt_parts},
        {"instructions", instructions},
    };
    res.set_content(out.dump(), "application/json");
});

// ── Get session info (includes delegated child / subagent rows) ──
// Cheap (no history): clients poll it to reattach to a running turn
// (`generating`, `turn`) and to refetch /messages only when
// `message_count` / `updated_at` moved.
svr.Get("/session/([^/]+)", [](const httplib::Request& req, httplib::Response& res) {
    std::string sid = url_decode(req.matches[1]);
    ScopedSessionLog scoped_log(sid);
    if (auto s = qcode::session::get_session_info(sid)) {
        auto info = session_public_json(*s);
        info["message_count"] = s->message_count;
        info["updated_at"] = s->last_active_at;
        bool generating = false;
        uint64_t turn = 0;
        std::vector<std::string> queued_prompts;
        if (auto live = find_session(sid)) {
            std::lock_guard<std::mutex> lock(live->queue_mutex);
            generating = live->generating;
            turn = live->active_turn;
            queued_prompts = live->pending_prompts;
        }
        info["generating"] = generating;
        info["turn"] = turn;
        // Prompts the server will still feed to the turn. Clients reconcile
        // their optimistic list against this instead of trusting events alone.
        info["queued_prompts"] = queued_prompts;
        res.set_content(info.dump(), "application/json");
        return;
    }
    res.status = 404;
    res.set_content(R"({"error":"session not found"})", "application/json");
});

// ── Set agent mode (plan <-> orchestrator <-> autonomous/monitor), matching TUI/WebUI toggle ──
svr.Post("/session/([^/]+)/mode", [](const httplib::Request& req, httplib::Response& res) {
    std::string sid = url_decode(req.matches[1]);
    if (sid.empty() || !qcode::session::is_valid_session_id(sid)) {
        res.status = 400;
        res.set_content(R"({"error":"invalid session_id"})", "application/json");
        return;
    }
    nlohmann::json body;
    if (!parse_object_body(req.body, res, body)) return;
    if (!check_fields(body, res, {{"agent_mode", FieldType::String}, {"reasoning_mode", FieldType::String}})) return;
    std::string agent_mode = body.value("agent_mode", "");
    std::string reasoning_mode = body.value("reasoning_mode", "");
    auto stored = qcode::session::get_session_modes(sid);
    if (agent_mode.empty()) {
        agent_mode = stored.first.empty() ? std::string(qcode::kDefaultAgentMode) : stored.first;
    }
    agent_mode = qcode::normalize_agent_mode(agent_mode);
    if (reasoning_mode.empty()) {
        reasoning_mode = stored.second.empty() ? "off" : stored.second;
    }
    qcode::session::set_session_modes(sid, agent_mode, reasoning_mode);
    res.set_content(nlohmann::json({
        {"ok", true},
        {"id", sid},
        {"agent_mode", agent_mode},
        {"reasoning_mode", reasoning_mode}
    }).dump(), "application/json");
});

// ── Set session provider/model (per-session persistence without needing a turn) ──
svr.Post("/session/([^/]+)/model", [providers_list](const httplib::Request& req, httplib::Response& res) {
    std::string sid = url_decode(req.matches[1]);
    if (sid.empty() || !qcode::session::is_valid_session_id(sid)) {
        res.status = 400;
        res.set_content(R"({"error":"invalid session_id"})", "application/json");
        return;
    }
    nlohmann::json body;
    if (!parse_object_body(req.body, res, body)) return;
    if (!check_fields(body, res, {{"provider", FieldType::String}, {"model", FieldType::String}})) return;
    std::string provider = body.value("provider", "");
    std::string model = body.value("model", "");
    if (provider.empty() || model.empty()) {
        res.status = 400;
        res.set_content(R"({"error":"provider and model required"})", "application/json");
        return;
    }
    const auto resolved = resolve_provider_model(*providers_list, provider, model, res);
    if (!resolved.provider || !resolved.model) return;
    qcode::session::set_session_provider_model(sid, resolved.provider->id, resolved.model->id);
    res.set_content(nlohmann::json({
        {"ok", true},
        {"id", sid},
        {"provider", resolved.provider->id},
        {"model", resolved.model->id}
    }).dump(), "application/json");
});

// ── Delete session ──
svr.Delete("/session/([^/]+)", [](const httplib::Request& req, httplib::Response& res) {
    std::string sid = url_decode(req.matches[1]);
    if (!qcode::session::is_valid_session_id(sid)) {
        res.status = 400;
        res.set_content(R"({"error":"invalid session_id"})", "application/json");
        return;
    }

    // Find any child sessions so we can cancel active generations on them too
    auto children = qcode::session::get_child_session_ids(sid);

    // Cancel any active generation on that session and child sessions
    {
        std::lock_guard<std::mutex> lock(g_sessions_mutex);
        auto cancel_gen = [](const std::string& target_id) {
            auto it = g_sessions.find(target_id);
            if (it != g_sessions.end()) {
                abort_turn(*it->second);
                g_sessions.erase(it);
            }
        };
        cancel_gen(sid);
        for (const auto& child_id : children) {
            cancel_gen(child_id);
        }
    }

    // Prune and abort any in-memory tasks belonging to this session or its children
    qcode::TaskTool::delete_session_tasks(sid);
    for (const auto& child_id : children) {
        qcode::TaskTool::delete_session_tasks(child_id);
    }

    // Delete from database (cascades to children)
    qcode::session::delete_session(sid);

    // Release the log sinks for sessions that no longer exist. Files stay
    // on disk; this only frees the in-memory handles.
    qcode::server::prune_session_logs();

    res.set_content(R"({"ok":true})", "application/json");
});

// ── Clear session messages (truncate history) ──
svr.Post("/session/([^/]+)/clear", [](const httplib::Request& req, httplib::Response& res) {
    std::string sid = url_decode(req.matches[1]);
    if (!qcode::session::is_valid_session_id(sid)) {
        res.status = 400;
        res.set_content(R"({"error":"invalid session_id"})", "application/json");
        return;
    }

    // Permanently truncate the persisted history in SQLite.
    if (!qcode::session::overwrite_session_history(sid, {})) {
        res.status = 409;
        res.set_content(R"({"error":"session changed in another process; reload and retry"})",
                        "application/json");
        return;
    }

    res.set_content(R"({"ok":true})", "application/json");
});

// ── Get session message history ──
svr.Get("/session/([^/]+)/messages", [](const httplib::Request& req, httplib::Response& res) {
    std::string sid = url_decode(req.matches[1]);
    ScopedSessionLog scoped_log(sid);
    if (!qcode::session::is_valid_session_id(sid)) {
        res.status = 400;
        res.set_content(R"({"error":"invalid session_id"})", "application/json");
        return;
    }
    size_t limit = std::numeric_limits<size_t>::max();
    if (req.has_param("limit")) {
        try { limit = std::stoul(req.get_param_value("limit")); } catch (...) {}
    }
    size_t tail = std::numeric_limits<size_t>::max();
    if (req.has_param("tail")) {
        try { tail = std::stoul(req.get_param_value("tail")); } catch (...) {}
    }
    res.set_content(session_messages_json(sid, limit, tail).dump(), "application/json");
});

    // ── Get session logs ──
    auto handle_session_logs = [](const httplib::Request& req, httplib::Response& res) {
        std::string sid = url_decode(req.matches[1]);
        bool session_live = false;
        {
            std::lock_guard<std::mutex> lock(g_sessions_mutex);
            if (g_sessions.find(sid) != g_sessions.end()) session_live = true;
        }
        if (!session_live) {
            session_live = qcode::session::session_exists(sid);
        }
        if (!session_live) {
            res.status = 404;
            res.set_content(R"({"error":"session not found"})", "application/json");
            return;
        }
        if (!g_session_logger) {
            res.status = 503;
            res.set_content(R"({"error":"session logger not active"})", "application/json");
            return;
        }

        g_session_logger->flush();
        std::string log_path = g_session_logger->path_for(sid);
        std::error_code ec;
        bool exists = std::filesystem::exists(log_path, ec);
        size_t file_bytes = exists ? std::filesystem::file_size(log_path, ec) : 0;

        size_t limit = 1000;
        if (req.has_param("lines")) {
            try { limit = std::stoul(req.get_param_value("lines")); } catch (...) {}
        }

        std::vector<std::string> lines;
        if (exists && file_bytes > 0) {
            std::ifstream f(log_path);
            std::string line;
            while (std::getline(f, line)) {
                lines.push_back(std::move(line));
                if (lines.size() > limit * 2) {
                    lines.erase(lines.begin(), lines.begin() + (lines.size() - limit));
                }
            }
            if (lines.size() > limit) {
                lines.erase(lines.begin(), lines.begin() + (lines.size() - limit));
            }
        }

        std::string content;
        for (const auto& l : lines) {
            content += l;
            content += "\n";
        }

        if (req.has_param("raw") || (req.has_header("Accept") && req.get_header_value("Accept") == "text/plain")) {
            res.set_content(content, "text/plain; charset=utf-8");
        } else {
            nlohmann::json j = {
                {"session_id", sid},
                {"log", content},
                {"path", log_path},
                {"exists", exists},
                {"size_bytes", file_bytes},
                {"line_count", lines.size()}
            };
            res.set_content(j.dump(2), "application/json");
        }
    };

    svr.Get("/session/([^/]+)/logs", handle_session_logs);
    svr.Get("/api/session/([^/]+)/logs", handle_session_logs);

    // ── Get unscoped server logs ──
    auto handle_server_logs = [](const httplib::Request& req, httplib::Response& res) {
        if (!g_session_logger) {
            res.status = 503;
            res.set_content(R"({"error":"session logger not active"})", "application/json");
            return;
        }

        g_session_logger->flush();
        std::string log_path = g_session_logger->path_for("");
        std::error_code ec;
        bool exists = std::filesystem::exists(log_path, ec);
        size_t file_bytes = exists ? std::filesystem::file_size(log_path, ec) : 0;

        size_t limit = 1000;
        if (req.has_param("lines")) {
            try { limit = std::stoul(req.get_param_value("lines")); } catch (...) {}
        }

        std::vector<std::string> lines;
        if (exists && file_bytes > 0) {
            std::ifstream f(log_path);
            std::string line;
            while (std::getline(f, line)) {
                lines.push_back(std::move(line));
                if (lines.size() > limit * 2) {
                    lines.erase(lines.begin(), lines.begin() + (lines.size() - limit));
                }
            }
            if (lines.size() > limit) {
                lines.erase(lines.begin(), lines.begin() + (lines.size() - limit));
            }
        }

        std::string content;
        for (const auto& l : lines) {
            content += l;
            content += "\n";
        }

        if (req.has_param("raw") || (req.has_header("Accept") && req.get_header_value("Accept") == "text/plain")) {
            res.set_content(content, "text/plain; charset=utf-8");
        } else {
            nlohmann::json j = {
                {"log", content},
                {"path", log_path},
                {"exists", exists},
                {"size_bytes", file_bytes},
                {"line_count", lines.size()}
            };
            res.set_content(j.dump(2), "application/json");
        }
    };

    svr.Get("/logs", handle_server_logs);
    svr.Get("/api/logs", handle_server_logs);

    register_session_ops_routes(svr, providers_list);
}

}  // namespace server
}  // namespace qcode
