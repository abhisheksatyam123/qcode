#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>

namespace qcode {
namespace codex {

// Codex CLI's public ChatGPT OAuth client id (from ~/.codex/auth.json's
// tokens.oauth_provenance.client_id when present).
constexpr const char* kCodexClientId = "app_EMoamEEZ73f0CkXaXp7hrann";
constexpr const char* kCodexRefreshUrl = "https://auth.openai.com/oauth/token";
constexpr const char* kCodexScope = "openid profile email";

struct CodexCredentials {
  std::string access_token;
  std::string refresh_token;
  std::string id_token;
  std::string account_id;
  std::string client_id;
  std::string last_refresh;
  // Unix seconds from the access token JWT `exp` claim; 0 when unavailable.
  int64_t access_expires_at = 0;
};

// $CODEX_AUTH_FILE, else $CODEX_HOME/auth.json, else ~/.codex/auth.json.
std::filesystem::path get_codex_auth_path();

// $CODEX_HOME/installation_id or ~/.codex/installation_id contents (trimmed).
std::string get_codex_installation_id();

// Reads the Codex CLI auth document (ChatGPT mode tokens).
std::optional<CodexCredentials> read_codex_credentials(
    const std::filesystem::path& path = get_codex_auth_path());

// True when the access token is missing, expired, or near expiry.
bool is_codex_token_expired(const CodexCredentials& creds);

// Refreshes via auth.openai.com and atomically rewrites auth.json (0600)
// preserving unrelated fields. Honors CODEX_REFRESH_TOKEN_URL_OVERRIDE.
std::optional<CodexCredentials> refresh_codex_token(
    const CodexCredentials& creds,
    const std::filesystem::path& path = get_codex_auth_path());

}  // namespace codex
}  // namespace qcode
