#include <qcode/providers/provider_limits.h>

#include <qcode/config/config.h>
#include <qcode/core/logger.h>
#include <qcode/core/ssl_config.h>

#include "core/http_client.h"
#include "providers/anthropic/anthropic_oauth.h"
#include "providers/codex/codex_oauth.h"
#include "providers/internal/opencode_zen_headers.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <future>
#include <iomanip>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include <httplib.h>
#include <nlohmann/json.hpp>

namespace qcode {
namespace {

using json = nlohmann::json;

constexpr int kLimitsCacheTtlSeconds = 30;
constexpr const char* kAntigravityUserAgent =
    "antigravity/cli/1.5.32 (aidev_client; os_type=linux; arch=amd64; "
    "cl=1045645575; auth_method=consumer)";
constexpr const char* kCodexUserAgent =
    "codex_exec/0.178.0 (Ubuntu 26.4.0; x86_64) VTE/8400 (codex_exec; 0.178.0)";

struct HttpResult {
  bool ok = false;
  int status = 0;
  std::string body;
};

// Performs one HTTPS GET or JSON POST with the same TLS/address-family
// handling as the provider transports. Network failures return ok=false.
HttpResult http_request(const std::string& host, const std::string& path,
                        const httplib::Headers& headers,
                        const std::string* body = nullptr) {
  httplib::Client client("https://" + host);
  qcode::http::configure_client_tls(client, true);
  qcode::http::pin_working_address_family(client, host, 443);
  client.set_connection_timeout(5);
  client.set_read_timeout(12);
  client.set_write_timeout(10);
  httplib::Result res =
      body != nullptr
          ? client.Post(path, headers, *body, "application/json")
          : client.Get(path, headers);
  if (!res) return {};
  HttpResult out;
  out.ok = true;
  out.status = res->status;
  out.body = res->body;
  return out;
}

double number_field(const json& obj, const char* key, double fallback) {
  if (!obj.is_object()) return fallback;
  const auto it = obj.find(key);
  if (it == obj.end() || !it->is_number()) return fallback;
  return it->get<double>();
}

std::optional<double> optional_number_field(const json& obj, const char* key) {
  if (!obj.is_object()) return std::nullopt;
  const auto it = obj.find(key);
  if (it == obj.end() || !it->is_number()) return std::nullopt;
  return it->get<double>();
}

std::string string_field(const json& obj, const char* key,
                         const std::string& fallback = {}) {
  if (!obj.is_object()) return fallback;
  const auto it = obj.find(key);
  if (it == obj.end() || !it->is_string()) return fallback;
  return it->get<std::string>();
}

double clamp_percent(double value) {
  if (!std::isfinite(value)) return 0.0;
  return std::max(0.0, std::min(100.0, value));
}

std::string iso8601_utc(int64_t unix_seconds) {
  if (unix_seconds <= 0) return {};
  const std::time_t t = static_cast<std::time_t>(unix_seconds);
  std::tm tm{};
#if defined(_WIN32)
  gmtime_s(&tm, &t);
#else
  gmtime_r(&t, &tm);
#endif
  std::ostringstream out;
  out << std::put_time(&tm, "%Y-%m-%dT%H:%M:%SZ");
  return out.str();
}

json make_provider(const char* id, const char* name) {
  return {
      {"id", id},
      {"name", name},
      {"plan", ""},
      {"status", "ok"},
      {"error", nullptr},
      {"groups", json::array()},
  };
}

json make_error(json provider, const std::string& status,
                const std::string& error) {
  provider["status"] = status;
  provider["error"] = error;
  provider["groups"] = json::array();
  return provider;
}

json make_group(std::string name, std::string description, json windows) {
  return {
      {"name", std::move(name)},
      {"description", std::move(description)},
      {"windows", std::move(windows)},
  };
}

json make_window(const char* kind, const char* label, int64_t window_seconds,
                 double used_percent, const std::string& resets_at,
                 const std::string& description = {}) {
  const double used = clamp_percent(used_percent);
  json window = {
      {"kind", kind},
      {"label", label},
      {"window_seconds", window_seconds},
      {"used_percent", used},
      {"remaining_percent", clamp_percent(100.0 - used)},
      {"resets_at", resets_at.empty() ? json(nullptr) : json(resets_at)},
  };
  if (!description.empty()) window["description"] = description;
  return window;
}

void sort_windows(json& windows) {
  if (!windows.is_array()) return;
  std::stable_sort(windows.begin(), windows.end(),
                   [](const json& a, const json& b) {
                     return string_field(a, "kind") == "hourly" &&
                            string_field(b, "kind") != "hourly";
                   });
}

std::string http_status_error(int status) {
  if (status == 401 || status == 403) {
    return "Authentication failed (HTTP " + std::to_string(status) + ")";
  }
  if (status == 429) return "Rate limited (HTTP 429)";
  return "HTTP " + std::to_string(status);
}

void log_failure(const char* provider, const std::string& error) {
  LOG_WARN("Provider limits unavailable for {}: {}", provider, error);
}

std::string capitalize_ascii(std::string value) {
  if (!value.empty()) {
    value[0] = static_cast<char>(
        std::toupper(static_cast<unsigned char>(value[0])));
  }
  return value;
}

std::string opencode_provider_api_key(const char* provider_id) {
  try {
    std::ifstream file(config_path());
    if (!file) return {};
    const auto document = json::parse(file);
    const auto provider_it = document.find("provider");
    if (provider_it == document.end() || !provider_it->is_object()) {
      return {};
    }
    const auto provider_entry = provider_it->find(provider_id);
    if (provider_entry == provider_it->end() || !provider_entry->is_object()) {
      return {};
    }
    const auto options_it = provider_entry->find("options");
    if (options_it == provider_entry->end() || !options_it->is_object()) {
      return {};
    }
    return string_field(*options_it, "apiKey");
  } catch (const std::exception&) {
    return {};
  }
}

bool opencode_has_api_key() {
  if (const char* env = std::getenv("OPENCODE_API_KEY");
      env && *env != '\0' && std::string(env) != "public") {
    return true;
  }
  const std::string key = opencode_provider_api_key("opencode");
  return !key.empty() && key != "public";
}

// ── Antigravity ──────────────────────────────────────────────────────────

httplib::Headers antigravity_headers(const std::string& token) {
  httplib::Headers headers;
  headers.emplace("Authorization", "Bearer " + token);
  headers.emplace("User-Agent", kAntigravityUserAgent);
  headers.emplace("Accept", "application/json");
  return headers;
}

std::string antigravity_plan_from_license(const std::string& token) {
  const auto response = http_request("aicode.googleapis.com",
                                     "/v1alpha:fetchLicenses",
                                     antigravity_headers(token));
  if (!response.ok || response.status != 200) return {};
  try {
    const auto document = json::parse(response.body);
    const auto it = document.find("licenses");
    if (it == document.end() || !it->is_array()) return {};
    for (const auto& license : *it) {
      const auto name = string_field(license, "tierDisplayName");
      if (!name.empty()) return name;
    }
  } catch (const std::exception&) {
  }
  return {};
}

json fetch_antigravity() {
  json provider = make_provider("antigravity", "Antigravity");
  std::string token = get_antigravity_token();
  if (token.empty()) {
    return make_error(std::move(provider), "unauthenticated", "Not signed in");
  }

  const std::string body = R"({"project":"aicode-consumers"})";
  auto request = [&](const std::string& access_token) {
    return http_request("daily-cloudcode-pa.googleapis.com",
                        "/v1internal:retrieveUserQuotaSummary",
                        antigravity_headers(access_token), &body);
  };
  auto response = request(token);
  if (response.ok && response.status == 401) {
    const auto fresh = get_antigravity_token(/*force_refresh=*/true);
    if (!fresh.empty() && fresh != token) {
      token = fresh;
      response = request(token);
    }
  }
  if (!response.ok) {
    const std::string error = "Network error";
    log_failure("antigravity", error);
    return make_error(std::move(provider), "error", error);
  }
  if (response.status != 200) {
    const std::string error = http_status_error(response.status);
    log_failure("antigravity", error);
    return make_error(std::move(provider), "error", error);
  }

  try {
    const auto document = json::parse(response.body);
    json groups = json::array();
    const auto groups_it = document.find("groups");
    if (groups_it != document.end() && groups_it->is_array()) {
      for (const auto& group : *groups_it) {
        json windows = json::array();
        const auto buckets_it = group.find("buckets");
        if (buckets_it != group.end() && buckets_it->is_array()) {
          for (const auto& bucket : *buckets_it) {
            const std::string window_name = string_field(bucket, "window");
            const bool weekly = window_name == "weekly";
            const double remaining =
                number_field(bucket, "remainingFraction", 1.0);
            windows.push_back(make_window(
                weekly ? "weekly" : "hourly",
                weekly ? "Weekly limit" : "5-hour limit",
                weekly ? 604800 : 18000, (1.0 - remaining) * 100.0,
                string_field(bucket, "resetTime"),
                string_field(bucket, "description")));
          }
        }
        if (windows.empty()) continue;
        sort_windows(windows);
        groups.push_back(make_group(string_field(group, "displayName"),
                                    string_field(group, "description"),
                                    std::move(windows)));
      }
    }
    if (groups.empty()) {
      const std::string error = "No quota data returned";
      log_failure("antigravity", error);
      return make_error(std::move(provider), "error", error);
    }
    provider["plan"] = antigravity_plan_from_license(token);
    provider["groups"] = std::move(groups);
    return provider;
  } catch (const std::exception&) {
    const std::string error = "Invalid response";
    log_failure("antigravity", error);
    return make_error(std::move(provider), "error", error);
  }
}

// ── OpenAI / Codex ───────────────────────────────────────────────────────

std::string codex_plan_label(const std::string& raw) {
  if (raw.empty()) return {};
  std::string lower = raw;
  for (auto& ch : lower) {
    ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
  }
  if (lower == "plus") return "ChatGPT Plus";
  if (lower == "pro") return "ChatGPT Pro";
  if (lower == "team") return "ChatGPT Team";
  if (lower == "business") return "ChatGPT Business";
  if (lower == "enterprise") return "ChatGPT Enterprise";
  if (lower == "edu") return "ChatGPT Edu";
  if (lower == "free") return "ChatGPT Free";
  return "ChatGPT " + capitalize_ascii(raw);
}

httplib::Headers codex_headers(const CodexAuthInfo& auth) {
  httplib::Headers headers;
  headers.emplace("Authorization", "Bearer " + auth.access_token);
  if (!auth.account_id.empty()) {
    headers.emplace("chatgpt-account-id", auth.account_id);
  }
  headers.emplace("User-Agent", kCodexUserAgent);
  headers.emplace("originator", "codex_exec");
  headers.emplace("version", "0.178.0");
  headers.emplace("Accept", "application/json");
  if (!auth.installation_id.empty()) {
    headers.emplace("x-codex-installation-id", auth.installation_id);
  }
  return headers;
}

std::optional<json> parse_codex_window(const json& window, bool primary) {
  if (!window.is_object()) return std::nullopt;
  const double used = number_field(window, "used_percent", 0.0);
  const double raw_seconds = number_field(
      window, "limit_window_seconds", primary ? 18000.0 : 604800.0);
  const int64_t window_seconds = static_cast<int64_t>(raw_seconds);
  const bool weekly = raw_seconds >= 3 * 24 * 60 * 60;
  std::string resets_at;
  if (const auto reset_at = optional_number_field(window, "reset_at");
      reset_at && *reset_at > 0) {
    resets_at = iso8601_utc(static_cast<int64_t>(*reset_at));
  } else if (const auto reset_after =
                 optional_number_field(window, "reset_after_seconds");
             reset_after && *reset_after > 0) {
    resets_at =
        iso8601_utc(static_cast<int64_t>(std::time(nullptr)) +
                    static_cast<int64_t>(*reset_after));
  }
  return make_window(weekly ? "weekly" : "hourly",
                     weekly ? "Weekly limit" : "5-hour limit",
                     window_seconds > 0 ? window_seconds
                                        : (weekly ? 604800 : 18000),
                     used, resets_at);
}

json fetch_codex() {
  json provider = make_provider("codex", "OpenAI / Codex");
  CodexAuthInfo auth = get_codex_auth();
  if (!auth.authenticated()) {
    return make_error(std::move(provider), "unauthenticated", "Not signed in");
  }

  auto request = [&](const CodexAuthInfo& credentials) {
    return http_request("chatgpt.com", "/backend-api/wham/usage",
                        codex_headers(credentials));
  };
  auto response = request(auth);
  if (response.ok && response.status == 401) {
    const auto fresh = get_codex_auth(/*force_refresh=*/true);
    if (fresh.authenticated() && fresh.access_token != auth.access_token) {
      auth = fresh;
      response = request(auth);
    }
  }
  if (!response.ok) {
    const std::string error = "Network error";
    log_failure("codex", error);
    return make_error(std::move(provider), "error", error);
  }
  if (response.status != 200) {
    const std::string error = http_status_error(response.status);
    log_failure("codex", error);
    return make_error(std::move(provider), "error", error);
  }

  try {
    const auto document = json::parse(response.body);
    const auto rate_it = document.find("rate_limit");
    if (rate_it == document.end() || !rate_it->is_object()) {
      const std::string error = "No rate-limit data returned";
      log_failure("codex", error);
      return make_error(std::move(provider), "error", error);
    }
    json windows = json::array();
    if (const auto primary_it = rate_it->find("primary_window");
        primary_it != rate_it->end()) {
      if (const auto parsed = parse_codex_window(*primary_it, true)) {
        windows.push_back(*parsed);
      }
    }
    if (const auto secondary_it = rate_it->find("secondary_window");
        secondary_it != rate_it->end()) {
      if (const auto parsed = parse_codex_window(*secondary_it, false)) {
        windows.push_back(*parsed);
      }
    }
    if (windows.empty()) {
      const std::string error = "No rate-limit windows returned";
      log_failure("codex", error);
      return make_error(std::move(provider), "error", error);
    }
    sort_windows(windows);
    provider["plan"] = codex_plan_label(string_field(document, "plan_type"));
    const auto limit_reached = rate_it->find("limit_reached");
    if (limit_reached != rate_it->end() && limit_reached->is_boolean()) {
      provider["limit_reached"] = *limit_reached;
    }
    provider["groups"] =
        json::array({make_group("", "", std::move(windows))});
    return provider;
  } catch (const std::exception&) {
    const std::string error = "Invalid response";
    log_failure("codex", error);
    return make_error(std::move(provider), "error", error);
  }
}

// ── Anthropic (Claude Code OAuth) ────────────────────────────────────────

std::string claude_plan_label(const std::string& raw) {
  if (raw.empty()) return {};
  std::string lower = raw;
  for (auto& ch : lower) {
    ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
  }
  if (lower == "pro") return "Claude Pro";
  if (lower == "max") return "Claude Max";
  if (lower == "team") return "Claude Team";
  if (lower == "enterprise") return "Claude Enterprise";
  if (lower == "free") return "Claude Free";
  return "Claude " + capitalize_ascii(raw);
}

httplib::Headers anthropic_headers(const std::string& token) {
  httplib::Headers headers;
  headers.emplace("Authorization", "Bearer " + token);
  headers.emplace("anthropic-beta", "oauth-2025-04-20");
  headers.emplace("anthropic-version", "2023-06-01");
  headers.emplace("Accept", "application/json");
  headers.emplace("User-Agent",
                  std::string("claude-cli/") +
                      anthropic::kClaudeCliVersion + " (external, cli)");
  return headers;
}

std::optional<double> anthropic_used_percent(const json& obj) {
  for (const char* key : {"percent_precise", "utilization_precise",
                          "percent", "utilization"}) {
    if (const auto value = optional_number_field(obj, key)) return value;
  }
  return std::nullopt;
}

json fetch_anthropic() {
  json provider = make_provider("anthropic", "Anthropic");
  std::string token = get_anthropic_token();
  if (token.empty()) {
    return make_error(std::move(provider), "unauthenticated", "Not signed in");
  }

  auto request = [&](const std::string& access_token) {
    return http_request("api.anthropic.com", "/api/oauth/usage",
                        anthropic_headers(access_token));
  };
  auto response = request(token);
  if (response.ok && (response.status == 401 || response.status == 403)) {
    const auto fresh = get_anthropic_token(/*force_refresh=*/true);
    if (!fresh.empty() && fresh != token) {
      token = fresh;
      response = request(token);
    }
  }
  if (!response.ok) {
    const std::string error = "Network error";
    log_failure("anthropic", error);
    return make_error(std::move(provider), "error", error);
  }
  if (response.status != 200) {
    const std::string error = http_status_error(response.status);
    log_failure("anthropic", error);
    return make_error(std::move(provider), "error", error);
  }

  try {
    const auto document = json::parse(response.body);
    std::optional<json> hourly;
    std::optional<json> weekly;

    const auto limits_it = document.find("limits");
    if (limits_it != document.end() && limits_it->is_array()) {
      for (const auto& item : *limits_it) {
        if (!item.is_object()) continue;
        const std::string kind = string_field(item, "kind");
        const bool is_hourly =
            kind == "session" || kind == "five_hour" || kind == "hourly";
        const bool is_weekly =
            kind == "weekly_all" || kind == "weekly";
        if (!is_hourly && !is_weekly) continue;
        const auto used = anthropic_used_percent(item);
        if (!used) continue;
        auto window = make_window(
            is_weekly ? "weekly" : "hourly",
            is_weekly ? "Weekly limit" : "5-hour limit",
            is_weekly ? 604800 : 18000, *used,
            string_field(item, "resets_at"));
        if (is_weekly && !weekly) {
          weekly = std::move(window);
        } else if (is_hourly && !hourly) {
          hourly = std::move(window);
        }
      }
    }

    auto fill_from_top_level = [&](const char* key, bool is_weekly) {
      auto& target = is_weekly ? weekly : hourly;
      if (target) return;
      const auto it = document.find(key);
      if (it == document.end() || !it->is_object()) return;
      const auto used = anthropic_used_percent(*it);
      if (!used) return;
      target = make_window(is_weekly ? "weekly" : "hourly",
                           is_weekly ? "Weekly limit" : "5-hour limit",
                           is_weekly ? 604800 : 18000, *used,
                           string_field(*it, "resets_at"));
    };
    fill_from_top_level("five_hour", false);
    fill_from_top_level("seven_day", true);

    json windows = json::array();
    if (hourly) windows.push_back(std::move(*hourly));
    if (weekly) windows.push_back(std::move(*weekly));
    if (windows.empty()) {
      const std::string error = "No usage data returned";
      log_failure("anthropic", error);
      return make_error(std::move(provider), "error", error);
    }
    const auto credentials = anthropic::read_claude_credentials();
    provider["plan"] =
        claude_plan_label(credentials ? credentials->subscription_type : "");
    provider["groups"] =
        json::array({make_group("", "", std::move(windows))});
    return provider;
  } catch (const std::exception&) {
    const std::string error = "Invalid response";
    log_failure("anthropic", error);
    return make_error(std::move(provider), "error", error);
  }
}

// ── OpenCode Go ─────────────────────────────────────────────────────────

std::string opencode_go_api_key() {
  // Mirror resolve_opencode_go (registry.cpp): a Go-specific env key wins,
  // then the generic OpenCode key, then the config file. The config entry
  // is checked first below so an explicit Go key in opencode.json is never
  // shadowed by a Zen key in OPENCODE_API_KEY.
  if (const char* env = std::getenv("OPENCODE_GO_API_KEY");
      env && *env != '\0') {
    return env;
  }
  const std::string configured = opencode_provider_api_key("opencode-go");
  if (!configured.empty()) return configured;
  if (const char* env = std::getenv("OPENCODE_API_KEY");
      env && *env != '\0' && std::string(env) != "public") {
    return env;
  }
  return {};
}

httplib::Headers opencode_go_headers(const std::string& token) {
  httplib::Headers headers;
  headers.emplace("Authorization", "Bearer " + token);
  headers.emplace("Accept", "application/json");
  // opencode.ai sits behind Cloudflare, which rejects generic client
  // signatures (HTTP 403 error 1010); the OpenCode client identity is
  // required, same as for Zen inference calls.
  providers::apply_opencode_zen_headers(headers);
  return headers;
}

json fetch_opencode_go() {
  json provider = make_provider("opencode-go", "OpenCode Go");
  const std::string token = opencode_go_api_key();
  if (token.empty() || token == "public") {
    return make_error(std::move(provider), "unauthenticated",
                      "No Go API key configured");
  }

  const auto response = http_request("opencode.ai", "/inference/go/v1/usage",
                                     opencode_go_headers(token));
  if (!response.ok) {
    const std::string error = "Network error";
    log_failure("opencode-go", error);
    return make_error(std::move(provider), "error", error);
  }
  if (response.status != 200) {
    const std::string error = http_status_error(response.status);
    log_failure("opencode-go", error);
    return make_error(std::move(provider), "error", error);
  }

  try {
    const auto document = json::parse(response.body);
    const auto usage_it = document.find("usage");
    const json& usage_root =
        (usage_it != document.end() && usage_it->is_object()) ? *usage_it
                                                              : document;
    struct GoWindow {
      const char* key;
      const char* kind;
      const char* label;
      int64_t window_seconds;
    };
    constexpr GoWindow kWindows[] = {
        {"rolling", "rolling", "Rolling limit", 18000},
        {"weekly", "weekly", "Weekly limit", 604800},
        {"monthly", "monthly", "Monthly limit", 2592000},
    };
    json windows = json::array();
    for (const auto& spec : kWindows) {
      const auto it = usage_root.find(spec.key);
      if (it == usage_root.end() || !it->is_object()) continue;
      const auto used = optional_number_field(*it, "percent");
      if (!used) continue;
      windows.push_back(make_window(spec.kind, spec.label,
                                    spec.window_seconds, *used,
                                    string_field(*it, "resetsAt")));
    }
    if (windows.empty()) {
      const std::string error = "No usage data returned";
      log_failure("opencode-go", error);
      return make_error(std::move(provider), "error", error);
    }
    provider["plan"] = "Go";
    provider["groups"] =
        json::array({make_group("", "", std::move(windows))});
    return provider;
  } catch (const std::exception&) {
    const std::string error = "Invalid response";
    log_failure("opencode-go", error);
    return make_error(std::move(provider), "error", error);
  }
}

// ── OpenCode Zen / free pool ────────────────────────────────────────────

json fetch_opencode() {
  json provider = make_provider("opencode", "OpenCode Zen");
  const bool has_key = opencode_has_api_key();
  provider["plan"] = has_key ? "Zen API" : "Free";
  provider["note"] =
      has_key
          ? "OpenCode Zen usage limits for API keys are served by OpenCode "
            "Console and require workspace credentials."
          : "OpenCode Zen does not expose free-pool usage, and qcode's direct "
            "requests are rejected by Zen even though the OpenCode CLI works. "
            "Limits cannot be read here.";
  return provider;
}

template <typename Fn>
json run_fetch(const char* id, const char* name, Fn&& fn) {
  try {
    return fn();
  } catch (const std::exception& error) {
    LOG_WARN("Provider limits fetch failed for {}: {}", id, error.what());
    return make_error(make_provider(id, name), "error", "Internal error");
  }
}

json collect_provider_limits() {
  auto antigravity = std::async(std::launch::async, [] {
    return run_fetch("antigravity", "Antigravity", fetch_antigravity);
  });
  auto codex = std::async(std::launch::async, [] {
    return run_fetch("codex", "OpenAI / Codex", fetch_codex);
  });
  auto anthropic = std::async(std::launch::async, [] {
    return run_fetch("anthropic", "Anthropic", fetch_anthropic);
  });
  auto opencode = std::async(std::launch::async, [] {
    return run_fetch("opencode", "OpenCode Zen", fetch_opencode);
  });
  auto opencode_go = std::async(std::launch::async, [] {
    return run_fetch("opencode-go", "OpenCode Go", fetch_opencode_go);
  });

  json providers = json::array();
  providers.push_back(antigravity.get());
  providers.push_back(codex.get());
  providers.push_back(anthropic.get());
  providers.push_back(opencode.get());
  providers.push_back(opencode_go.get());

  json result;
  result["updated_at"] = static_cast<int64_t>(std::time(nullptr));
  result["ttl_seconds"] = kLimitsCacheTtlSeconds;
  result["providers"] = std::move(providers);
  return result;
}

}  // namespace

nlohmann::json get_provider_limits(bool refresh) {
  static std::mutex mutex;
  static std::optional<json> cache;
  static std::chrono::steady_clock::time_point fetched_at;

  std::lock_guard<std::mutex> lock(mutex);
  const auto now = std::chrono::steady_clock::now();
  if (!refresh && cache.has_value() &&
      now - fetched_at < std::chrono::seconds(kLimitsCacheTtlSeconds)) {
    return *cache;
  }
  json fresh = collect_provider_limits();
  fetched_at = std::chrono::steady_clock::now();
  cache = fresh;
  return fresh;
}

}  // namespace qcode
