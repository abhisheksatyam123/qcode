#include <qcode/config/config.h>
#include <qcode/core/ssl_config.h>
#include <qcode/transform/gemini_transform.h>
#include <qcode/transform/provider_transform.h>
#include "core/http_client.h"
#include "providers/anthropic/anthropic_oauth.h"
#include "providers/codex/codex_oauth.h"
#include "providers/internal/opencode_zen_headers.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <map>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <unordered_set>
#include <nlohmann/json.hpp>
#include <httplib.h>

#include <qcode/core/logger.h>

#if defined(__linux__)
#include <dlfcn.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace qcode {

using ordered_json = nlohmann::ordered_json;
// OpenCode uses these bundled Antigravity OAuth client credentials to refresh
// the token stored by the Antigravity CLI.
constexpr const char* kAntigravityOAuthClientId =
    "1071006060591-tmhssin2h21lcre235vtolojh4g403ep.apps.googleusercontent.com";
constexpr const char* kAntigravityOAuthClientSecret =
    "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";

// Skip refresh retries for a while after a hard failure (invalid_grant, etc).
constexpr int kOAuthRefreshBackoffSec = 300;

static bool antigravity_token_expired(const std::string& expiry) {
    // Format: 2026-07-10T23:01:11.63815062+05:30 — parse wall-clock prefix.
    if (expiry.size() < 19) return true;
    std::tm tm{};
    std::istringstream ss(expiry.substr(0, 19));
    ss >> std::get_time(&tm, "%Y-%m-%dT%H:%M:%S");
    if (ss.fail()) return true;
    tm.tm_isdst = -1;
    const auto expiry_time = std::mktime(&tm);
    if (expiry_time < 0) return true;
    // Refresh one minute early.
    return std::time(nullptr) >= (expiry_time - 60);
}

static std::string normalize_api_url(std::string url) {
    while (!url.empty() && url.back() == '/') url.pop_back();
    return url;
}

std::string get_openrouter_api_key() {
    if (const char* key = std::getenv("OPENROUTER_API_KEY");
        key != nullptr && *key != '\0') {
        return key;
    }
    const char* home = std::getenv("HOME");
    std::vector<std::filesystem::path> candidates;
    if (home) {
        candidates.push_back(std::filesystem::path(home) / ".bashrc");
        candidates.push_back(std::filesystem::path(home) / ".profile");
        candidates.push_back(std::filesystem::path(home) / ".env");
    }
    candidates.push_back(".env");
    for (const auto& path : candidates) {
        std::error_code ec;
        if (!std::filesystem::exists(path, ec)) continue;
        std::ifstream file(path);
        if (!file.is_open()) continue;
        std::string line;
        while (std::getline(file, line)) {
            auto pos = line.find("OPENROUTER_API_KEY=");
            if (pos != std::string::npos) {
                std::string val = line.substr(pos + 19);
                while (!val.empty() && (val.front() == '"' || val.front() == '\'')) val.erase(val.begin());
                while (!val.empty() && (val.back() == '"' || val.back() == '\'' || val.back() == '\r' || val.back() == ' ')) val.pop_back();
                if (!val.empty()) return val;
            }
        }
    }
    return "";
}

static std::string resolve_config_value(const ordered_json& value) {
    if (!value.is_string()) return "";
    const auto text = value.get<std::string>();
    constexpr std::string_view prefix = "{env:";
    if (text.starts_with(prefix) && text.ends_with('}')) {
        const auto name = text.substr(prefix.size(), text.size() - prefix.size() - 1);
        if (const char* env = std::getenv(name.c_str())) return env;
        if (name == "OPENROUTER_API_KEY") return get_openrouter_api_key();
        return "";
    }
    return text;
}

static constexpr const char* kOpenRouterReferer = "https://opencode.ai/";

// GET https://opencode.ai/zen/v1/models no longer accepts these; they answer
// 400 ModelError or 410 ModelDeprecated. Live ids on a non-chat API (Jev /
// SystemOne) are excluded too. Drop from the picker even if an old
// opencode.json lists them. Keep this in sync with the live chat free pool
// (verified 2026-12-15): big-pickle, mimo-v2.6-flash-free,
// deepseek-v4.1-flash-free, iceman-free, nemotron-3.5-super-vl-free,
// nemotron-3.5-lightning-free, hy4-flash-free, flint-v1.1-free,
// subq-savant-1.4-free (responses), muse-ember-1.1-free (responses).
// (jev-1.13-free is live but speaks the separate SystemOne API, not chat.)
static bool zen_id_is_retired(const std::string& id) {
    static const std::unordered_set<std::string> kRetired{
        // Former headline free-pool ids.
        "space-bunny-free", "x-preview-f-free", "ox-alpha", "ox alpha",
        "hy3-free", "hy3-preview-free", "laguna-s-2.1-free",
        "nemotron-3-super-free",
        "mimo-v2.5-free", "mimo-v2-flash-free", "mimo-v2-omni-free",
        "minimax-m2.1-free", "minimax-m2.5-free", "minimax-m3-free",
        "kimi-k2.5-free", "north-mini-code-free", "glm-4.7-free",
        "glm-5-free", "qwen3.6-plus-free",
        // Deprecated preview/free experiments.
        "fledge-alpha-free", "ll-alpha-free", "cat-jam-free",
        "ring-2.6-1t-free", "step-5-preview-free",
        "longcat-2.0-free", "longcat-2.5-preview-free", "deepseek-v4-flash-free",
        "exo-free", "nemotron-3-ultra-free", "minimax-m3.1-flash-free",
        "ling-2.6-flash-free", "ling-3.0-flash-free",
        "ling-3.0-flash-fin-free", "ling-3.0-tiny-free",
        "ling-3.1-flash-free", "trinity-large-preview-free",
        // Retired 2026-12-15: flint-40b-free answers 400 "Model is
        // unavailable" (successor flint-v1.1-free); seaglass-alpha-free
        // answers 410 ModelDeprecated.
        "flint-40b-free", "seaglass-alpha-free",
        "muse-spark-1.2-contributor-free",
        "muse-spark-1.3-contributor-free",
        // Live, but SystemOne structured-decision models rather than chat.
        "jev-1.13", "jev-1.13-free"};
    return kRetired.contains(id);
}

static void header_if_absent(std::map<std::string, std::string>& headers,
                             const std::string& key,
                             const std::string& value) {
    if (!headers.contains(key)) headers.emplace(key, value);
}

// Well-known endpoints/headers only when opencode.json omitted them.
static void fill_known_provider_defaults(ProviderInfo& provider) {
    if (provider.id == "opencode-go" || provider.id == "opencode_go") {
        // Go's unified gateway serves chat-completions, responses, messages
        // and Google generateContent under one base URL. Go needs its own
        // provider id: /zen/v1 is the pay-as-you-go Zen pool and rejects a Go
        // subscription key with "Insufficient account funds".
        if (provider.api_url.empty()) {
            provider.api_url = "https://opencode.ai/inference/go/v1";
        }
        header_if_absent(provider.headers, "User-Agent",
                         providers::kOpenCodeZenUserAgent);
        header_if_absent(provider.headers, "x-opencode-client",
                         providers::kOpenCodeZenClient);
    } else if (provider.id == "opencode") {
        if (provider.api_url.empty()) {
            provider.api_url = "https://opencode.ai/zen/v1";
        }
        header_if_absent(provider.headers, "User-Agent",
                         providers::kOpenCodeZenUserAgent);
        header_if_absent(provider.headers, "x-opencode-client",
                         providers::kOpenCodeZenClient);
    } else if (provider.id == "openrouter") {
        if (provider.api_url.empty()) {
            provider.api_url = "https://openrouter.ai/api/v1";
        }
        header_if_absent(provider.headers, "HTTP-Referer", kOpenRouterReferer);
        header_if_absent(provider.headers, "X-Title", "opencode");
    } else if (provider.id == "antigravity") {
        if (provider.api_url.empty()) {
            provider.api_url =
                "https://daily-cloudcode-pa.googleapis.com/v1internal";
        }
    } else if (provider.id == "anthropic") {
        if (provider.api_url.empty()) {
            provider.api_url = "https://api.anthropic.com";
        }
        if (provider.protocol.empty()) {
            provider.protocol = "messages";
        }
    } else if (provider.id == "codex") {
        if (provider.api_url.empty()) {
            provider.api_url = "https://chatgpt.com/backend-api/codex";
        }
        provider.protocol = "responses";
    } else if (provider.id == "openai") {
        if (provider.api_url.empty()) {
            provider.api_url = "https://api.openai.com/v1";
        }
        if (provider.protocol.empty()) {
            provider.protocol = "chat_completions";
        }
    }
}

// Protocol/reasoning inference only when JSON left the field empty.
static void finalize_configured_models(const ProviderInfo& provider,
                                       std::vector<ModelInfo>& models) {
    for (auto& model : models) {
        ProviderTransform::apply_reasoning_defaults(model);
        if (!model.protocol.empty()) continue;
        if (provider.id == "opencode-go" || provider.id == "opencode_go") {
            model.protocol =
                ProviderTransform::opencode_go_api_protocol(model.id);
        } else if (provider.id == "opencode") {
            model.protocol = ProviderTransform::zen_api_protocol(model.id);
        } else if (provider.id == "anthropic") {
            model.protocol = "messages";
        } else if (provider.id == "codex") {
            model.protocol = "responses";
        } else if (!provider.protocol.empty()) {
            model.protocol = provider.protocol;
        } else {
            model.protocol = "chat_completions";
        }
    }
}

static std::string form_encode(std::string_view value) {
    std::ostringstream encoded;
    encoded << std::uppercase << std::hex;
    for (const auto ch : value) {
        const auto c = static_cast<unsigned char>(ch);
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            encoded << ch;
        } else {
            encoded << '%' << std::setw(2) << std::setfill('0')
                    << static_cast<int>(c);
        }
    }
    return encoded.str();
}

#if defined(__linux__)
// Antigravity keyring fallback (I1). libsecret has no dev headers in this
// build, so its tiny ABI surface is declared locally and resolved with dlopen.
namespace {

struct AntigravitySecretSchemaAttribute {
    const char* name;
    int type;  // SECRET_SCHEMA_ATTRIBUTE_STRING = 0
};

struct AntigravitySecretSchema {
    const char* name;
    int flags;  // SECRET_SCHEMA_DONT_MATCH_NAME = 1 << 1
    AntigravitySecretSchemaAttribute attributes[32];
    int reserved;
    void* reserved1;
    void* reserved2;
    void* reserved3;
    void* reserved4;
    void* reserved5;
    void* reserved6;
    void* reserved7;
};

using AntigravitySecretLookupFn = char* (*)(const AntigravitySecretSchema*, void*,
                                            void**, ...);
using AntigravitySecretFreeFn = void (*)(char*);
using AntigravityGErrorFreeFn = void (*)(void*);

constexpr std::time_t kKeyringFailureBackoffSec = 60;

// Returns the stored Antigravity token JSON from the Secret Service keyring
// (service=gemini, username=antigravity), or "" on any failure. Never logs
// the secret. A failed attempt is not repeated for kKeyringFailureBackoffSec.
std::string lookup_antigravity_keyring_secret() {
    if (const char* disable = std::getenv("QCODE_DISABLE_KEYRING");
        disable != nullptr && *disable != '\0' && std::string(disable) != "0") {
        return "";
    }

    static std::mutex keyring_mutex;
    static std::time_t last_failure = 0;
    {
        std::lock_guard<std::mutex> lock(keyring_mutex);
        if (last_failure > 0 &&
            std::time(nullptr) - last_failure < kKeyringFailureBackoffSec) {
            return "";
        }
    }
    const auto fail = []() {
        std::lock_guard<std::mutex> lock(keyring_mutex);
        last_failure = std::time(nullptr);
        return std::string{};
    };

    void* secret_lib = dlopen("libsecret-1.so.0", RTLD_NOW | RTLD_LOCAL);
    if (secret_lib == nullptr) return fail();
    auto lookup = reinterpret_cast<AntigravitySecretLookupFn>(
        dlsym(secret_lib, "secret_password_lookup_sync"));
    auto free_password = reinterpret_cast<AntigravitySecretFreeFn>(
        dlsym(secret_lib, "secret_password_free"));
    if (lookup == nullptr || free_password == nullptr) return fail();

    AntigravitySecretSchema schema{};
    schema.name = "org.freedesktop.Secret.Generic";
    schema.flags = 1 << 1;  // SECRET_SCHEMA_DONT_MATCH_NAME
    schema.attributes[0] = {"service", 0};
    schema.attributes[1] = {"username", 0};
    schema.attributes[2] = {nullptr, 0};

    void* error = nullptr;
    char* password = lookup(&schema, nullptr, &error, "service", "gemini",
                            "username", "antigravity",
                            static_cast<const char*>(nullptr));
    if (error != nullptr) {
        // GError is opaque here; free it through glib when it is available.
        if (void* glib = dlopen("libglib-2.0.so.0", RTLD_NOW | RTLD_LOCAL)) {
            if (auto g_error_free = reinterpret_cast<AntigravityGErrorFreeFn>(
                    dlsym(glib, "g_error_free"))) {
                g_error_free(error);
            }
        }
        if (password != nullptr) free_password(password);
        return fail();
    }
    if (password == nullptr) return fail();
    std::string secret(password);
    free_password(password);
    return secret;
}

// Restores the token file from the keyring when it is missing. Writes
// <path>.tmp with mode 0600 and renames it into place. Returns false on any
// failure, leaving the caller on the normal (missing file) path.
bool restore_antigravity_token_from_keyring(const std::filesystem::path& token_path) {
    const auto secret = lookup_antigravity_keyring_secret();
    if (secret.empty()) return false;
    try {
        const auto document = ordered_json::parse(secret);
        if (!document.contains("token") || !document["token"].is_object()) {
            return false;
        }
    } catch (const std::exception&) {
        return false;
    }

    std::error_code ec;
    if (token_path.has_parent_path()) {
        std::filesystem::create_directories(token_path.parent_path(), ec);
    }
    auto temp_path = token_path;
    temp_path += ".tmp";
    const int fd = ::open(temp_path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) return false;
    bool ok = ::fchmod(fd, 0600) == 0;
    std::size_t offset = 0;
    while (ok && offset < secret.size()) {
        const auto written = ::write(fd, secret.data() + offset, secret.size() - offset);
        if (written <= 0) {
            ok = false;
        } else {
            offset += static_cast<std::size_t>(written);
        }
    }
    if (ok) ok = ::fsync(fd) == 0;
    if (::close(fd) != 0) ok = false;
    if (ok) {
        std::filesystem::rename(temp_path, token_path, ec);
        ok = !ec;
    }
    if (!ok) {
        std::filesystem::remove(temp_path, ec);
        return false;
    }
    LOG_INFO("Antigravity token restored from the keyring");
    return true;
}

}  // namespace
#endif  // defined(__linux__)

std::string get_antigravity_token(bool force_refresh) {
    if (const char* token = std::getenv("ANTIGRAVITY_API_KEY");
        token != nullptr && *token != '\0') {
        return token;
    }

    std::filesystem::path token_path;
    bool default_token_path = false;
    if (const char* configured = std::getenv("ANTIGRAVITY_TOKEN_FILE")) {
        token_path = configured;
    } else if (const char* home = std::getenv("HOME")) {
        token_path = std::filesystem::path(home) /
                     ".gemini/antigravity-cli/antigravity-oauth-token";
        default_token_path = true;
    }
    if (token_path.empty()) return "";

    ordered_json document;
    try {
        std::ifstream input(token_path);
#if defined(__linux__)
        if (!input && default_token_path &&
            restore_antigravity_token_from_keyring(token_path)) {
            input.open(token_path);
        }
#else
        (void)default_token_path;
#endif
        if (!input) return "";
        document = ordered_json::parse(input);
    } catch (const std::exception& error) {
        LOG_ERROR("Unable to read Antigravity token file: {}", error.what());
        return "";
    }

    if (!document.contains("token") || !document["token"].is_object()) {
        LOG_ERROR("Antigravity token file has no token object");
        return "";
    }
    auto& token = document["token"];
    const auto access_token = token.value("access_token", "");
    const auto refresh_token = token.value("refresh_token", "");
    const char* client_id = std::getenv("ANTIGRAVITY_OAUTH_CLIENT_ID");
    const char* client_secret = std::getenv("ANTIGRAVITY_OAUTH_CLIENT_SECRET");
    if (client_id == nullptr || *client_id == '\0') {
        client_id = kAntigravityOAuthClientId;
    }
    if (client_secret == nullptr || *client_secret == '\0') {
        client_secret = kAntigravityOAuthClientSecret;
    }
    if (refresh_token.empty() || client_id == nullptr || *client_id == '\0') {
        return access_token;
    }

    // Reuse a still-valid access token unless a forced refresh was requested.
    const auto expiry = token.value("expiry", "");
    if (!force_refresh && !expiry.empty() && !antigravity_token_expired(expiry)) {
        return access_token;
    }

    static std::mutex refresh_mutex;
    static std::time_t last_refresh_failure = 0;
    {
        std::lock_guard<std::mutex> lock(refresh_mutex);
        if (!force_refresh && last_refresh_failure > 0 &&
            std::time(nullptr) - last_refresh_failure < kOAuthRefreshBackoffSec) {
            return access_token;
        }
    }

    auto body = "grant_type=refresh_token&refresh_token=" +
                form_encode(refresh_token) + "&client_id=" +
                form_encode(client_id);
    if (client_secret != nullptr && *client_secret != '\0') {
        body += "&client_secret=" + form_encode(client_secret);
    }
    httplib::Client client("https://oauth2.googleapis.com");
    qcode::http::configure_client_tls(client, true);
    qcode::http::pin_working_address_family(client, "oauth2.googleapis.com",
                                             443);
    client.set_connection_timeout(5);
    client.set_read_timeout(10);
    const auto response =
        client.Post("/token", body, "application/x-www-form-urlencoded");
    if (!response || response->status != 200) {
        LOG_ERROR("Antigravity OAuth refresh failed with status {}",
                  response ? response->status : 0);
        std::lock_guard<std::mutex> lock(refresh_mutex);
        last_refresh_failure = std::time(nullptr);
        return access_token;
    }
    try {
        const auto refreshed = ordered_json::parse(response->body);
        const auto fresh_token = refreshed.value("access_token", "");
        if (fresh_token.empty()) return access_token;
        token["access_token"] = fresh_token;
        if (refreshed.contains("expires_in")) {
            token["expires_in"] = refreshed["expires_in"];
            const auto expires_in = refreshed["expires_in"].get<int>();
            const auto expiry_time = std::time(nullptr) + expires_in;
            std::tm tm{};
            localtime_r(&expiry_time, &tm);
            std::ostringstream expiry_out;
            expiry_out << std::put_time(&tm, "%Y-%m-%dT%H:%M:%S");
            token["expiry"] = expiry_out.str();
        }
        const auto temporary = token_path.string() + ".tmp";
        {
            std::ofstream output(temporary, std::ios::trunc);
            output << document.dump(2);
        }
        std::error_code error;
        std::filesystem::rename(temporary, token_path, error);
        if (error) std::filesystem::remove(temporary);
        {
            std::lock_guard<std::mutex> lock(refresh_mutex);
            last_refresh_failure = 0;
        }
        return fresh_token;
    } catch (const std::exception& error) {
        LOG_ERROR("Unable to parse Antigravity OAuth response: {}", error.what());
        std::lock_guard<std::mutex> lock(refresh_mutex);
        last_refresh_failure = std::time(nullptr);
    }
    return access_token;
}

bool antigravity_token_needs_refresh() {
    if (const char* token = std::getenv("ANTIGRAVITY_API_KEY");
        token != nullptr && *token != '\0') {
        return false;
    }
    std::filesystem::path token_path;
    if (const char* configured = std::getenv("ANTIGRAVITY_TOKEN_FILE")) {
        token_path = configured;
    } else if (const char* home = std::getenv("HOME")) {
        token_path = std::filesystem::path(home) /
                     ".gemini/antigravity-cli/antigravity-oauth-token";
    }
    if (token_path.empty()) return true;
    try {
        std::ifstream input(token_path);
        if (!input) return true;
        const auto document = ordered_json::parse(input);
        if (!document.contains("token") || !document["token"].is_object()) {
            return true;
        }
        const auto& token = document["token"];
        if (token.value("access_token", "").empty()) return true;
        const auto expiry = token.value("expiry", "");
        if (!antigravity_token_expired(expiry)) return false;

#ifdef QCODE_TESTING
        return true;
#else
        const auto token_before = token.value("access_token", "");
        const auto fresh = get_antigravity_token();
        return fresh.empty() || fresh == token_before;
#endif
    } catch (...) {
        return true;
    }
}

std::string get_anthropic_token(bool force_refresh) {
    if (const char* key = std::getenv("ANTHROPIC_API_KEY");
        key != nullptr && *key != '\0') {
        return key;
    }
    const auto creds = anthropic::read_claude_credentials();
    if (!creds || creds->access_token.empty()) {
        return "";
    }
    if (!force_refresh && !anthropic::is_claude_token_expired(creds->expires_at_ms)) {
        return creds->access_token;
    }

    static std::mutex refresh_mutex;
    std::lock_guard<std::mutex> lock(refresh_mutex);

    // Cross-process recovery: check if external process refreshed token on disk
    const auto fresh_disk = anthropic::read_claude_credentials();
    if (fresh_disk && fresh_disk->access_token != creds->access_token &&
        !anthropic::is_claude_token_expired(fresh_disk->expires_at_ms)) {
        return fresh_disk->access_token;
    }

    if (creds->refresh_token.empty()) {
        return creds->access_token;
    }

    const auto refreshed = anthropic::refresh_claude_token(creds->refresh_token);
    if (refreshed) {
        return refreshed->access_token;
    }
    return creds->access_token;
}

bool is_anthropic_oauth() {
    if (const char* key = std::getenv("ANTHROPIC_API_KEY");
        key != nullptr && *key != '\0') {
        return std::string_view(key).starts_with("sk-ant-oat");
    }
    const auto creds = anthropic::read_claude_credentials();
    return creds.has_value() && !creds->access_token.empty();
}

bool anthropic_token_needs_refresh() {
    if (const char* key = std::getenv("ANTHROPIC_API_KEY");
        key != nullptr && *key != '\0') {
        return false;
    }
    const auto creds = anthropic::read_claude_credentials();
    if (!creds || creds->access_token.empty()) {
        return true;
    }
    return anthropic::is_claude_token_expired(creds->expires_at_ms);
}

bool login_anthropic_oauth(std::string* out_error) {
    return anthropic::login_anthropic_oauth(out_error);
}

CodexAuthInfo get_codex_auth(bool force_refresh) {
    CodexAuthInfo out;
    auto creds = codex::read_codex_credentials();
    if (!creds) return out;

    bool needs_refresh = force_refresh || codex::is_codex_token_expired(*creds);
    if (needs_refresh && !creds->refresh_token.empty()) {
        static std::mutex refresh_mutex;
        static std::time_t last_refresh_failure = 0;
        bool skip = false;
        if (!force_refresh) {
            std::lock_guard<std::mutex> lock(refresh_mutex);
            if (last_refresh_failure > 0 &&
                std::time(nullptr) - last_refresh_failure < kOAuthRefreshBackoffSec) {
                skip = true;
            }
        }
        if (!skip) {
            std::lock_guard<std::mutex> lock(refresh_mutex);
            if (!force_refresh) {
                // Another thread may have refreshed auth.json while we waited.
                const auto disk = codex::read_codex_credentials();
                if (disk && !disk->access_token.empty() &&
                    disk->access_token != creds->access_token &&
                    !codex::is_codex_token_expired(*disk)) {
                    creds = disk;
                    needs_refresh = false;
                }
            }
            if (needs_refresh) {
                const auto refreshed = codex::refresh_codex_token(*creds);
                if (refreshed) {
                    creds = refreshed;
                    last_refresh_failure = 0;
                } else {
                    last_refresh_failure = std::time(nullptr);
                }
            }
        }
    }
    out.access_token = creds->access_token;
    out.account_id = creds->account_id;
    out.installation_id = codex::get_codex_installation_id();
    return out;
}

bool is_codex_authenticated() {
    return get_codex_auth(/*force_refresh=*/false).authenticated();
}

bool codex_token_needs_refresh() {
    const auto creds = codex::read_codex_credentials();
    return !creds || codex::is_codex_token_expired(*creds);
}

std::string config_path() {
    if (const char* configured = std::getenv("OPENCODE_CONFIG");
        configured != nullptr && *configured != '\0') {
        return configured;
    }
    if (const char* xdg = std::getenv("XDG_CONFIG_HOME");
        xdg != nullptr && *xdg != '\0') {
        return (std::filesystem::path(xdg) / "opencode/opencode.json").string();
    }
    if (const char* home = std::getenv("HOME"); home != nullptr && *home != '\0') {
        return (std::filesystem::path(home) / ".config/opencode/opencode.json")
            .string();
    }
    return "opencode.json";
}

std::string get_notes_root() {
    if (const char* r = std::getenv("QCODE_NOTES_ROOT")) return r;
    if (const char* r = std::getenv("OPENCODE_NOTES_ROOT")) return r;
    if (const char* h = std::getenv("HOME")) return std::string(h) + "/notes";
    return "notes";
}

namespace {

// Fill omitted endpoint/headers only. JSON models, protocol, and headers win.
static void apply_provider_runtime_defaults(ProviderInfo& provider) {
    fill_known_provider_defaults(provider);
    if (provider.id == "opencode") {
        std::erase_if(provider.models, [](const ModelInfo& model) {
            return zen_id_is_retired(model.id);
        });
    }
    if (provider.id == "antigravity") {
        // Only the supported Antigravity families (gemini-4-neon,
        // gemini-helium, claude-opus-5-5, claude-sonnet-5-5) reach the
        // picker; an old opencode.json entry such as gemini-4-hydrogen is
        // dropped with a warning instead of being offered.
        std::erase_if(provider.models, [](const ModelInfo& model) {
            if (gemini::is_supported_antigravity_model(model.id)) return false;
            LOG_WARN("antigravity: dropping unsupported model '{}' from opencode.json",
                     model.id);
            return true;
        });
    }
    if ((provider.id == "opencode-go" || provider.id == "opencode_go") &&
        provider.api_key.empty()) {
        // Prefer the Go-specific variable so a Go key is never attached to
        // the keyless Zen free pool. OPENCODE_API_KEY is the documented
        // fallback (official Codex/Hermes setup uses it for Go).
        if (const char* key = std::getenv("OPENCODE_GO_API_KEY");
            key && *key != '\0') {
            provider.api_key = key;
        } else if (const char* key = std::getenv("OPENCODE_API_KEY");
                   key && *key != '\0') {
            provider.api_key = key;
        }
    }
    if (provider.id == "openrouter" && provider.api_key.empty()) {
        const auto key = get_openrouter_api_key();
        if (!key.empty()) {
            provider.api_key = key;
        }
    }
    if (provider.id == "antigravity" && provider.api_key.empty()) {
        const auto token = get_antigravity_token();
        if (!token.empty()) {
            provider.api_key = token;
        }
    }
    if (provider.id == "anthropic" && provider.api_key.empty()) {
        const auto token = get_anthropic_token();
        if (!token.empty()) {
            provider.api_key = token;
        }
    }
    if (provider.id == "codex" && provider.api_key.empty()) {
        const auto auth = get_codex_auth();
        if (!auth.access_token.empty()) {
            provider.api_key = auth.access_token;
        }
    }
    if (provider.id == "openai" && provider.api_key.empty()) {
        if (const char* key = std::getenv("OPENAI_API_KEY"); key && *key != '\0') {
            provider.api_key = key;
        }
    }
    finalize_configured_models(provider, provider.models);
    LOG_INFO("{} from config: {} models api={}", provider.id,
             provider.models.size(),
             provider.api_url.empty() ? "(none)" : provider.api_url);
}

}  // namespace

// Provider ids with no client in this build. "cursor" (removed) is skipped so an
// old opencode.json entry never shows up in the picker; its models stay unused.
static bool is_supported_provider(std::string_view id) {
    return id != "cursor";
}

namespace {
std::mutex g_config_warnings_mutex;
std::vector<std::string> g_config_warnings;

// A value of the wrong type: logged and kept for config_warnings().
void warn_mistyped(const std::string& where, const char* key, const char* expected,
                   const nlohmann::ordered_json& got) {
    std::string message = where + "." + key + " should be " + expected + " (got " +
                          got.type_name() + "); ignored";
    LOG_WARN("opencode.json: {}", message);
    std::lock_guard<std::mutex> lock(g_config_warnings_mutex);
    g_config_warnings.push_back(std::move(message));
}

// Type-tolerant readers: a mistyped field must not abort the whole config.
// With `where` (e.g. "anthropic/claude-sonnet-5-5.limit") a present value of
// the wrong type is reported; absent and null values are silent.
std::string json_string(const nlohmann::ordered_json& obj, const char* key,
                        const std::string& where = {}, std::string fallback = {}) {
    const auto it = obj.find(key);
    if (it == obj.end() || it->is_null()) return fallback;
    if (it->is_string()) return it->get<std::string>();
    if (!where.empty()) warn_mistyped(where, key, "a string", *it);
    return fallback;
}
int json_int(const nlohmann::ordered_json& obj, const char* key,
             const std::string& where = {}) {
    const auto it = obj.find(key);
    if (it == obj.end() || it->is_null()) return 0;
    if (it->is_number()) return static_cast<int>(it->get<double>());
    if (!where.empty()) warn_mistyped(where, key, "a number", *it);
    return 0;
}
double json_number(const nlohmann::ordered_json& obj, const char* key,
                   const std::string& where = {}) {
    const auto it = obj.find(key);
    if (it == obj.end() || it->is_null()) return 0.0;
    if (it->is_number()) return it->get<double>();
    if (!where.empty()) warn_mistyped(where, key, "a number", *it);
    return 0.0;
}
bool json_bool(const nlohmann::ordered_json& obj, const char* key, bool fallback,
               const std::string& where = {}) {
    const auto it = obj.find(key);
    if (it == obj.end() || it->is_null()) return fallback;
    if (it->is_boolean()) return it->get<bool>();
    if (!where.empty()) warn_mistyped(where, key, "true or false", *it);
    return fallback;
}
// An object-valued key ("limit", "cost", ...); reports any other type.
bool json_object_at(const nlohmann::ordered_json& obj, const char* key,
                    const std::string& where) {
    const auto it = obj.find(key);
    if (it == obj.end() || it->is_null()) return false;
    if (it->is_object()) return true;
    warn_mistyped(where, key, "an object", *it);
    return false;
}
}  // namespace

std::vector<std::string> config_warnings() {
    std::lock_guard<std::mutex> lock(g_config_warnings_mutex);
    return g_config_warnings;
}

std::vector<ProviderInfo> load_providers_from_config() {
    std::vector<ProviderInfo> loaded;
    {
        std::lock_guard<std::mutex> lock(g_config_warnings_mutex);
        g_config_warnings.clear();
    }
    std::string path = config_path();
    LOG_DEBUG("load_providers: path={}", path);
    if (!std::filesystem::exists(path)) {
        LOG_WARN("Config not found at {} — add providers in that opencode.json",
                 path);
        return loaded;
    }
    try {
        std::ifstream file(path);
        ordered_json config = ordered_json::parse(file);
        std::unordered_set<std::string> disabled_providers;
        if (config.contains("disabled_providers") && config["disabled_providers"].is_array()) {
            for (const auto& item : config["disabled_providers"]) {
                if (item.is_string()) disabled_providers.insert(item.get<std::string>());
            }
        }
        std::optional<std::unordered_set<std::string>> enabled_providers;
        if (config.contains("enabled_providers") && config["enabled_providers"].is_array()) {
            std::unordered_set<std::string> set;
            for (const auto& item : config["enabled_providers"]) {
                if (item.is_string()) set.insert(item.get<std::string>());
            }
            enabled_providers = std::move(set);
        }

        // Top-level "model_defaults" apply to every provider's models.
        const ordered_json global_model_defaults =
            config.contains("model_defaults") && config["model_defaults"].is_object()
                ? config["model_defaults"]
                : ordered_json::object();
        if (config.contains("provider")) {
            for (auto& [prov_id, prov_data] : config["provider"].items()) {
                if (enabled_providers.has_value() && !enabled_providers->contains(prov_id)) {
                    continue;
                }
                if (disabled_providers.contains(prov_id)) {
                    continue;
                }
                if (!is_supported_provider(prov_id)) {
                    continue;
                }
                if (!prov_data.is_object()) {
                    warn_mistyped("provider", prov_id.c_str(), "an object", prov_data);
                    continue;
                }
                ProviderInfo prov;
                prov.id = prov_id;
                prov.name = json_string(prov_data, "name", prov_id, prov_id);
                const auto options = prov_data.value(
                    "options", ordered_json::object());
                prov.api_url = normalize_api_url(
                    resolve_config_value(options.value("baseURL", ordered_json{})));
                if (prov.api_url.empty()) {
                    prov.api_url = normalize_api_url(json_string(prov_data, "api", prov_id));
                }
                prov.api_key = resolve_config_value(
                    options.value("apiKey", ordered_json{}));
                if (options.contains("headers") && options["headers"].is_object()) {
                    for (const auto& [name, value] : options["headers"].items()) {
                        const auto resolved = resolve_config_value(value);
                        if (!resolved.empty()) prov.headers.emplace(name, resolved);
                    }
                }
                const auto package = json_string(prov_data, "npm", prov_id);
                if (options.contains("protocol") && options["protocol"].is_string()) {
                    prov.protocol = options["protocol"].get<std::string>();
                } else if (prov_data.contains("protocol") &&
                           prov_data["protocol"].is_string()) {
                    prov.protocol = prov_data["protocol"].get<std::string>();
                } else if (package == "@ai-sdk/openai") {
                    prov.protocol = "responses";
                } else {
                    prov.protocol = "chat_completions";
                }
                prov.project_id = resolve_config_value(
                    options.value("project", ordered_json{}));
                if (prov_data.contains("models") && !prov_data["models"].is_object()) {
                    warn_mistyped(prov_id, "models", "an object", prov_data["models"]);
                } else if (prov_data.contains("models")) {
                    // "model_defaults" (thinking, variants, limit, max_tokens,
                    // cost, ...) are merged under every model, top-level first,
                    // then the provider's (RFC 7386 merge patch: model keys win,
                    // a null value removes an inherited default).
                    ordered_json model_defaults = global_model_defaults;
                    if (prov_data.contains("model_defaults") &&
                        prov_data["model_defaults"].is_object()) {
                        model_defaults.merge_patch(prov_data["model_defaults"]);
                    }
                    for (auto& [model_id, raw_model_data] : prov_data["models"].items()) {
                        ordered_json model_data = model_defaults;
                        if (raw_model_data.is_object()) {
                            model_data.merge_patch(raw_model_data);
                        }
                        // Report a mistyped value by its path, e.g.
                        // "anthropic/claude-sonnet-5-5.limit.output".
                        const std::string where = prov_id + "/" + model_id;
                        ModelInfo model;
                        model.name = json_string(model_data, "name", where, model_id);
                        model.id = model_id;
                        if (json_object_at(model_data, "limit", where)) {
                            const auto& limit = model_data["limit"];
                            model.context_window = json_int(limit, "context", where + ".limit");
                            model.output_limit = json_int(limit, "output", where + ".limit");
                        }
                        model.max_tokens = json_int(model_data, "max_tokens", where);
                        if (json_object_at(model_data, "cost", where)) {
                            const auto& cost = model_data["cost"];
                            const std::string at = where + ".cost";
                            model.cost_configured = true;
                            model.input_cost = json_number(cost, "input", at);
                            model.output_cost = json_number(cost, "output", at);
                            model.cache_read_cost = json_number(cost, "cache_read", at);
                            model.cache_write_cost = json_number(cost, "cache_write", at);
                        }
                        if (json_object_at(model_data, "thinking", where)) {
                            const auto& thinking = model_data["thinking"];
                            const std::string at = where + ".thinking";
                            model.thinking_type = json_string(thinking, "type", at);
                            model.thinking_display = json_string(thinking, "display", at);
                            model.thinking_allow_off = json_bool(thinking, "allow_off", true, at);
                        }
                        // Sampling: "temperature" (number, or false = send
                        // none) and "top_p", at the model or under "options".
                        auto read_sampling = [&](const nlohmann::ordered_json& obj,
                                                 const std::string& at) {
                            if (const auto it = obj.find("temperature");
                                it != obj.end() && !it->is_null()) {
                                if (it->is_boolean()) {
                                    model.temperature_supported = it->get<bool>();
                                } else if (it->is_number()) {
                                    model.temperature = it->get<double>();
                                } else {
                                    warn_mistyped(at, "temperature", "a number or false", *it);
                                }
                            }
                            if (const auto it = obj.find("top_p");
                                it != obj.end() && !it->is_null()) {
                                if (it->is_number()) {
                                    model.top_p = it->get<double>();
                                } else {
                                    warn_mistyped(at, "top_p", "a number", *it);
                                }
                            }
                        };
                        read_sampling(model_data, where);
                        if (json_object_at(model_data, "options", where)) {
                            read_sampling(model_data["options"], where + ".options");
                        }
                        if (json_object_at(model_data, "compaction", where)) {
                            const auto& compaction = model_data["compaction"];
                            const std::string at = where + ".compaction";
                            model.auto_compact = json_bool(compaction, "auto", true, at);
                            model.compact_threshold =
                                json_int(compaction, "threshold_tokens", at);
                        }
                        model.tool_call = json_bool(model_data, "tool_call", false, where);
                        model.vision = json_bool(model_data, "vision", false, where);
                        if (model_data.contains("protocol") &&
                            model_data["protocol"].is_string()) {
                            model.protocol = model_data["protocol"].get<std::string>();
                        }
                        if (model_data.contains("reasoning")) {
                            if (model_data["reasoning"].is_boolean()) {
                                model.reasoning = model_data["reasoning"].get<bool>();
                            } else if (model_data["reasoning"].is_object()) {
                                model.reasoning = true;
                                const auto& reasoning = model_data["reasoning"];
                                if (reasoning.contains("efforts") &&
                                    reasoning["efforts"].is_array()) {
                                    for (const auto& effort : reasoning["efforts"]) {
                                        if (effort.is_string()) {
                                            model.reasoning_efforts.push_back(
                                                effort.get<std::string>());
                                        }
                                    }
                                }
                                model.reasoning_default =
                                    json_string(reasoning, "default", where + ".reasoning");
                                model.reasoning_field =
                                    json_string(reasoning, "field", where + ".reasoning");
                                model.reasoning_summary =
                                    json_string(reasoning, "summary",
                                                where + ".reasoning");
                            }
                        }
                        auto append_efforts = [&model](const ordered_json& value) {
                            if (!value.is_array()) return;
                            for (const auto& effort : value) {
                                if (effort.is_string()) {
                                    model.reasoning_efforts.push_back(
                                        effort.get<std::string>());
                                }
                            }
                        };
                        // An explicit "reasoning": false opts out of inherited
                        // variants (model_defaults) instead of contradicting it.
                        const bool reasoning_off =
                            model_data.contains("reasoning") &&
                            model_data["reasoning"].is_boolean() &&
                            !model_data["reasoning"].get<bool>();
                        const bool variant_objects =
                            !reasoning_off && model_data.contains("variants") &&
                            model_data["variants"].is_object();
                        if (variant_objects) {
                            // The variants object is authoritative: its keys (in
                            // file order) are the picker list. Older effort
                            // lists are ignored so merged defaults cannot
                            // reorder or resurrect removed variants.
                            model.reasoning_efforts.clear();
                            for (const auto& [variant_id, spec] :
                                 model_data["variants"].items()) {
                                if (variant_id.empty() || variant_id == "off") continue;
                                if (spec.is_object() &&
                                    spec.contains("disabled") &&
                                    spec["disabled"].is_boolean() &&
                                    spec["disabled"].get<bool>()) {
                                    continue;
                                }
                                VariantInfo variant;
                                variant.id = variant_id;
                                if (spec.is_object()) {
                                    const std::string at = where + ".variants." + variant_id;
                                    variant.label = json_string(spec, "label", at);
                                    variant.description = json_string(spec, "description", at);
                                    variant.effort = json_string(spec, "effort", at);
                                    variant.max_tokens = json_int(spec, "max_tokens", at);
                                    variant.budget_tokens = json_int(spec, "budget_tokens", at);
                                    variant.prompt = json_string(spec, "prompt", at);
                                }
                                model.reasoning_efforts.push_back(variant_id);
                                model.variants.push_back(std::move(variant));
                            }
                            model.reasoning = model.reasoning || !model.variants.empty();
                        } else {
                            if (model_data.contains("reasoning_efforts")) {
                                append_efforts(model_data["reasoning_efforts"]);
                            }
                            if (model_data.contains("variants")) {
                                append_efforts(model_data["variants"]);
                            }
                        }
                        {
                            // Drop duplicate ids (several sources may list one).
                            std::vector<std::string> unique;
                            for (auto& effort : model.reasoning_efforts) {
                                if (std::find(unique.begin(), unique.end(), effort) ==
                                    unique.end()) {
                                    unique.push_back(std::move(effort));
                                }
                            }
                            model.reasoning_efforts = std::move(unique);
                        }
                        if (model.reasoning_default.empty()) {
                            model.reasoning_default =
                                json_string(model_data, "reasoning_default", where);
                        }
                        if (model.reasoning_default.empty()) {
                            model.reasoning_default = json_string(model_data, "variant", where);
                        }
                        if (model.reasoning_field.empty() &&
                            model_data.contains("reasoning_field") &&
                            model_data["reasoning_field"].is_string()) {
                            model.reasoning_field =
                                model_data["reasoning_field"].get<std::string>();
                        }
                        ProviderTransform::apply_reasoning_defaults(model);
                        prov.models.push_back(std::move(model));
                    }
                }
                loaded.push_back(std::move(prov));
            }
        }


        for (auto& provider : loaded) {
            apply_provider_runtime_defaults(provider);
        }
    } catch (const std::exception& e) {
        LOG_ERROR("Config parse error: {}", e.what());
        std::lock_guard<std::mutex> lock(g_config_warnings_mutex);
        g_config_warnings.push_back(std::string("parse error: ") + e.what());
    }
    return loaded;
}

bool is_provider_authenticated(const ProviderInfo& provider) {
    if (!provider.api_key.empty()) return true;
    if (provider.id == "opencode-go" || provider.id == "opencode_go") {
        const char* key = std::getenv("OPENCODE_GO_API_KEY");
        if (key && *key != '\0') return true;
        key = std::getenv("OPENCODE_API_KEY");
        return key && *key != '\0';
    }
    if (provider.id == "opencode" || provider.name == "OpenCode Zen") return true;
    if (provider.id == "openrouter" || provider.name == "OpenRouter") {
        if (!provider.api_key.empty()) return true;
        if (!get_openrouter_api_key().empty()) return true;
    }
    if (provider.id == "antigravity" || provider.name == "Antigravity") {
        if (!get_antigravity_token().empty()) return true;
    }
    if (provider.id == "anthropic" || provider.name == "Anthropic") {
        const char* key = std::getenv("ANTHROPIC_API_KEY");
        if (key && *key != '\0') return true;
        if (!get_anthropic_token().empty()) return true;
    }
    if (provider.id == "codex" ||
        provider.name.find("Codex") != std::string::npos) {
        if (is_codex_authenticated()) return true;
    }
    if (provider.id == "openai" || provider.name == "OpenAI") {
        const char* key = std::getenv("OPENAI_API_KEY");
        if (key && *key != '\0') return true;
    }
    // Unit tests / mocks where api_url is empty
    if (provider.api_url.empty() && provider.api_key.empty()) return true;
    return false;
}

bool is_model_working(const ProviderInfo& provider, const ModelInfo& model) {
    if (model.id.empty()) return false;
    if (provider.id == "opencode" && zen_id_is_retired(model.id)) return false;
    // Antigravity serves only the supported families; an old opencode.json
    // entry (e.g. gemini-4-hydrogen) is never offered to or run by a subagent.
    if (provider.id == "antigravity" &&
        !gemini::is_supported_antigravity_model(model.id)) {
        return false;
    }
    // Delegation runs a tool loop: a model configured without tool calls
    // ("tool_call": false or absent) cannot serve it.
    if (!model.tool_call) return false;
    return true;
}

std::vector<ProviderInfo> filter_working_providers(const std::vector<ProviderInfo>& providers) {
    std::vector<ProviderInfo> result;
    for (const auto& prov : providers) {
        if (!is_provider_authenticated(prov)) continue;
        ProviderInfo filtered = prov;
        filtered.models.clear();
        for (const auto& model : prov.models) {
            if (is_model_working(prov, model)) {
                filtered.models.push_back(model);
            }
        }
        if (!filtered.models.empty()) {
            result.push_back(std::move(filtered));
        }
    }
    return result;
}

std::string format_provider_catalog_for_prompt(
    const std::vector<ProviderInfo>& providers,
    std::string_view current_provider_id,
    std::string_view current_model_id) {
    const auto working_providers = filter_working_providers(providers);
    const auto& catalog = working_providers.empty() ? providers : working_providers;
    if (catalog.empty()) return "";

    const bool has_self = !current_provider_id.empty() && !current_model_id.empty();
    std::string out = "### Models for subagents (from opencode.json)\n\n";
    out += "Pick the provider:model that fits each task (capability, speed, cost); pass it as "
           "`model` to `task`, or omit it for your own";
    if (has_self) {
        out += " (`" + std::string(current_provider_id) + ":" + std::string(current_model_id) + "`)";
    }
    out += ". No automatic fallback: failures return an error; resume with `task_id` and another "
           "`model`. Prices: USD per 1M input/output tokens.\n\n";
    char price[64];
    for (const auto& provider : catalog) {
        std::string lines;
        for (const auto& model : provider.models) {
            if (model.id.empty()) continue;
            lines += "  - `" + model.id + "`";
            if (!model.name.empty() && model.name != model.id) lines += " (" + model.name + ")";
            if (model.reasoning) lines += " [reasoning]";
            if (model.vision) lines += " [vision]";
            if (model.input_cost > 0 || model.output_cost > 0) {
                std::snprintf(price, sizeof(price), " $%g/$%g", model.input_cost, model.output_cost);
                lines += price;
            }
            const bool is_self = has_self &&
                (provider.id == current_provider_id || provider.name == current_provider_id) &&
                (model.id == current_model_id || model.name == current_model_id);
            if (is_self) lines += " [you]";
            lines += "\n";
        }
        if (lines.empty()) continue;
        out += "- **" + provider.id + "** (" + (provider.name.empty() ? provider.id : provider.name) +
               "):\n" + lines;
    }
    return out;
}

std::string format_provider_catalog_for_error(
    const std::vector<ProviderInfo>& providers,
    std::string_view current_provider_id,
    std::string_view current_model_id) {
    (void)current_provider_id;
    (void)current_model_id;
    const auto working_providers = filter_working_providers(providers);
    const auto& catalog = working_providers.empty() ? providers : working_providers;

    std::ostringstream ss;
    int count = 0;
    for (const auto& provider : catalog) {
        for (const auto& model : provider.models) {
            if (model.id.empty()) continue;

            if (count == 0) {
                ss << "Available models from opencode.json (use provider:model):\n";
            }
            ss << "- `" << provider.id << ":" << model.id << "`";
            if (!model.name.empty() && model.name != model.id) {
                ss << " (" << model.name << ")";
            }
            ss << "\n";
            ++count;
            if (count >= 64) {
                ss << "- ...\n";
                return ss.str();
            }
        }
    }
    return ss.str();
}

} // namespace qcode
