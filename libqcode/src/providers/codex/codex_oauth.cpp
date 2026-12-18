#include "codex_oauth.h"

#include <qcode/core/logger.h>
#include <qcode/core/ssl_config.h>
#include "core/http_client.h"

#include <chrono>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <string_view>

#include <httplib.h>
#include <nlohmann/json.hpp>

#if defined(__linux__) || defined(__APPLE__)
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace qcode {
namespace codex {

namespace {

using ordered_json = nlohmann::ordered_json;

std::string trim_copy(std::string value) {
  const auto first = value.find_first_not_of(" \t\r\n");
  if (first == std::string::npos) return {};
  const auto last = value.find_last_not_of(" \t\r\n");
  return value.substr(first, last - first + 1);
}

std::string base64url_decode(std::string_view input) {
  static constexpr int8_t kInvalid = -1;
  auto value = [](unsigned char c) -> int8_t {
    if (c >= 'A' && c <= 'Z') return static_cast<int8_t>(c - 'A');
    if (c >= 'a' && c <= 'z') return static_cast<int8_t>(c - 'a' + 26);
    if (c >= '0' && c <= '9') return static_cast<int8_t>(c - '0' + 52);
    if (c == '-') return 62;
    if (c == '_') return 63;
    return kInvalid;
  };
  std::string out;
  out.reserve((input.size() * 3) / 4);
  int buffer = 0;
  int bits = 0;
  for (const char ch : input) {
    if (ch == '=') break;
    const int digit = value(static_cast<unsigned char>(ch));
    if (digit < 0) continue;
    buffer = (buffer << 6) | digit;
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      out.push_back(static_cast<char>((buffer >> bits) & 0xFF));
    }
  }
  return out;
}

std::optional<ordered_json> decode_jwt_payload(const std::string& token) {
  const auto first = token.find('.');
  if (first == std::string::npos) return std::nullopt;
  const auto second = token.find('.', first + 1);
  if (second == std::string::npos || second == first + 1) return std::nullopt;
  const std::string decoded =
      base64url_decode(std::string_view(token).substr(first + 1, second - first - 1));
  if (decoded.empty()) return std::nullopt;
  try {
    return ordered_json::parse(decoded);
  } catch (const std::exception&) {
    return std::nullopt;
  }
}

int64_t jwt_expiry(const ordered_json& claims) {
  const auto it = claims.find("exp");
  if (it == claims.end()) return 0;
  if (it->is_number_integer()) return it->get<int64_t>();
  if (it->is_number()) return static_cast<int64_t>(it->get<double>());
  return 0;
}

std::string jwt_account_id(const ordered_json& claims) {
  const auto auth = claims.find("https://api.openai.com/auth");
  if (auth != claims.end() && auth->is_object()) {
    const auto account = auth->find("chatgpt_account_id");
    if (account != auth->end() && account->is_string()) {
      return account->get<std::string>();
    }
  }
  const auto direct = claims.find("chatgpt_account_id");
  if (direct != claims.end() && direct->is_string()) {
    return direct->get<std::string>();
  }
  return {};
}

std::string utc_now_iso8601() {
  const auto now = std::chrono::system_clock::now();
  const auto seconds = std::chrono::time_point_cast<std::chrono::seconds>(now);
  const auto micros =
      std::chrono::duration_cast<std::chrono::microseconds>(now - seconds).count();
  const std::time_t t = std::chrono::system_clock::to_time_t(seconds);
  std::tm tm{};
#if defined(_WIN32)
  gmtime_s(&tm, &t);
#else
  gmtime_r(&t, &tm);
#endif
  std::ostringstream out;
  out << std::put_time(&tm, "%Y-%m-%dT%H:%M:%S") << '.'
      << std::setw(6) << std::setfill('0') << micros << 'Z';
  return out.str();
}

int64_t parse_utc_iso8601(const std::string& value) {
  if (value.size() < 19) return 0;
  std::tm tm{};
  std::istringstream in(value.substr(0, 19));
  in >> std::get_time(&tm, "%Y-%m-%dT%H:%M:%S");
  if (in.fail()) return 0;
#if defined(__linux__) || defined(__APPLE__)
  return static_cast<int64_t>(timegm(&tm));
#else
  return static_cast<int64_t>(std::mktime(&tm));
#endif
}

bool write_auth_document(const std::filesystem::path& path,
                         const ordered_json& document) {
  std::error_code ec;
  if (path.has_parent_path()) {
    std::filesystem::create_directories(path.parent_path(), ec);
  }
  const std::string payload = document.dump(2) + "\n";
#if defined(__linux__) || defined(__APPLE__)
  const std::string temp =
      path.string() + ".tmp." + std::to_string(static_cast<long long>(::getpid()));
  const int fd = ::open(temp.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
  if (fd < 0) return false;
  bool ok = ::fchmod(fd, 0600) == 0;
  std::size_t offset = 0;
  while (ok && offset < payload.size()) {
    const auto written =
        ::write(fd, payload.data() + offset, payload.size() - offset);
    if (written <= 0) {
      ok = false;
    } else {
      offset += static_cast<std::size_t>(written);
    }
  }
  if (ok) ok = ::fsync(fd) == 0;
  if (::close(fd) != 0) ok = false;
  if (ok) {
    std::filesystem::rename(temp, path, ec);
    ok = !ec;
  }
  if (!ok) std::filesystem::remove(temp, ec);
  return ok;
#else
  const std::filesystem::path temp = path.string() + ".tmp";
  {
    std::ofstream out(temp, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    out << payload;
    if (!out) return false;
  }
  std::filesystem::permissions(
      temp,
      std::filesystem::perms::owner_read | std::filesystem::perms::owner_write,
      std::filesystem::perm_options::replace, ec);
  std::filesystem::rename(temp, path, ec);
  if (ec) {
    std::filesystem::remove(temp, ec);
    return false;
  }
  return true;
#endif
}

struct ParsedUrl {
  std::string origin;
  std::string host;
  int port = 443;
  std::string path = "/";
  bool https = true;
};

std::optional<ParsedUrl> parse_url(const std::string& url) {
  ParsedUrl parsed;
  const auto scheme_end = url.find("://");
  if (scheme_end == std::string::npos) return std::nullopt;
  const std::string scheme = url.substr(0, scheme_end);
  parsed.https = scheme != "http";
  parsed.port = parsed.https ? 443 : 80;
  const auto after_scheme = scheme_end + 3;
  const auto slash = url.find('/', after_scheme);
  std::string authority =
      slash == std::string::npos ? url.substr(after_scheme)
                                 : url.substr(after_scheme, slash - after_scheme);
  parsed.path = slash == std::string::npos ? "/" : url.substr(slash);
  // Strip any userinfo (not used by Codex).
  if (const auto at = authority.rfind('@'); at != std::string::npos) {
    authority = authority.substr(at + 1);
  }
  if (!authority.empty() && authority.front() == '[') {
    const auto close = authority.find(']');
    if (close == std::string::npos) return std::nullopt;
    parsed.host = authority.substr(1, close - 1);
    if (close + 1 < authority.size() && authority[close + 1] == ':') {
      try {
        parsed.port = std::stoi(authority.substr(close + 2));
      } catch (...) {
        return std::nullopt;
      }
    }
  } else if (const auto colon = authority.rfind(':');
             colon != std::string::npos &&
             authority.find(':') == colon) {
    parsed.host = authority.substr(0, colon);
    try {
      parsed.port = std::stoi(authority.substr(colon + 1));
    } catch (...) {
      return std::nullopt;
    }
  } else {
    parsed.host = authority;
  }
  if (parsed.host.empty()) return std::nullopt;
  parsed.origin = scheme + "://" + authority;
  return parsed;
}

std::optional<CodexCredentials> credentials_from_document(
    const ordered_json& document) {
  if (!document.contains("tokens") || !document["tokens"].is_object()) {
    return std::nullopt;
  }
  const auto& tokens = document["tokens"];
  CodexCredentials creds;
  creds.access_token = tokens.value("access_token", "");
  creds.refresh_token = tokens.value("refresh_token", "");
  creds.id_token = tokens.value("id_token", "");
  creds.account_id = tokens.value("account_id", "");
  if (tokens.contains("oauth_provenance") &&
      tokens["oauth_provenance"].is_object()) {
    creds.client_id = tokens["oauth_provenance"].value("client_id", "");
  }
  if (creds.client_id.empty()) creds.client_id = kCodexClientId;
  creds.last_refresh = document.value("last_refresh", "");
  if (const auto claims = decode_jwt_payload(creds.access_token)) {
    creds.access_expires_at = jwt_expiry(*claims);
    if (creds.account_id.empty()) creds.account_id = jwt_account_id(*claims);
  }
  if (creds.account_id.empty()) {
    if (const auto id_claims = decode_jwt_payload(creds.id_token)) {
      creds.account_id = jwt_account_id(*id_claims);
    }
  }
  return creds;
}

}  // namespace

std::filesystem::path get_codex_auth_path() {
  if (const char* file = std::getenv("CODEX_AUTH_FILE");
      file != nullptr && *file != '\0') {
    return file;
  }
  if (const char* home = std::getenv("CODEX_HOME");
      home != nullptr && *home != '\0') {
    return std::filesystem::path(home) / "auth.json";
  }
  if (const char* home = std::getenv("HOME");
      home != nullptr && *home != '\0') {
    return std::filesystem::path(home) / ".codex" / "auth.json";
  }
  return ".codex/auth.json";
}

std::string get_codex_installation_id() {
  std::filesystem::path path;
  if (const char* home = std::getenv("CODEX_HOME");
      home != nullptr && *home != '\0') {
    path = std::filesystem::path(home) / "installation_id";
  } else if (const char* user_home = std::getenv("HOME");
             user_home != nullptr && *user_home != '\0') {
    path = std::filesystem::path(user_home) / ".codex" / "installation_id";
  } else {
    return {};
  }
  std::ifstream in(path);
  if (!in) return {};
  std::string id;
  std::getline(in, id);
  return trim_copy(std::move(id));
}

std::optional<CodexCredentials> read_codex_credentials(
    const std::filesystem::path& path) {
  try {
    std::ifstream input(path);
    if (!input) return std::nullopt;
    const ordered_json document = ordered_json::parse(input);
    return credentials_from_document(document);
  } catch (const std::exception& error) {
    LOG_ERROR("Unable to read Codex auth file: {}", error.what());
    return std::nullopt;
  }
}

bool is_codex_token_expired(const CodexCredentials& creds) {
  if (creds.access_token.empty()) return true;
  const int64_t now = static_cast<int64_t>(std::time(nullptr));
  if (creds.access_expires_at > 0) {
    // Refresh five minutes early.
    return now >= creds.access_expires_at - 300;
  }
  // Fallback when the access token is opaque: Codex CLI refreshes after
  // eight days; its access tokens live for ten.
  if (!creds.last_refresh.empty()) {
    const int64_t refreshed = parse_utc_iso8601(creds.last_refresh);
    if (refreshed > 0) {
      return now >= refreshed + 8 * 24 * 60 * 60;
    }
  }
  return false;
}

std::optional<CodexCredentials> refresh_codex_token(
    const CodexCredentials& creds,
    const std::filesystem::path& path) {
  if (creds.refresh_token.empty()) return std::nullopt;
  const char* override_url = std::getenv("CODEX_REFRESH_TOKEN_URL_OVERRIDE");
  const std::string url =
      (override_url != nullptr && *override_url != '\0')
          ? std::string(override_url)
          : std::string(kCodexRefreshUrl);
  const auto parsed = parse_url(url);
  if (!parsed) {
    LOG_ERROR("Invalid Codex OAuth refresh URL: {}", url);
    return std::nullopt;
  }

  httplib::Client client(parsed->origin);
  qcode::http::configure_client_tls(client, true);
  qcode::http::pin_working_address_family(client, parsed->host, parsed->port);
  client.set_connection_timeout(10);
  client.set_read_timeout(20);

  const std::string client_id =
      creds.client_id.empty() ? std::string(kCodexClientId) : creds.client_id;
  const ordered_json body = {
      {"client_id", client_id},
      {"grant_type", "refresh_token"},
      {"refresh_token", creds.refresh_token},
      {"scope", kCodexScope},
  };
  const auto response =
      client.Post(parsed->path, body.dump(), "application/json");
  if (!response || response->status != 200) {
    LOG_ERROR("Codex OAuth refresh failed (status={}): {}",
              response ? response->status : 0,
              response ? response->body.substr(0, 500) : "no response");
    return std::nullopt;
  }

  try {
    const ordered_json refreshed = ordered_json::parse(response->body);
    const std::string fresh_access = refreshed.value("access_token", "");
    if (fresh_access.empty()) {
      LOG_ERROR("Codex OAuth refresh response has no access_token");
      return std::nullopt;
    }

    // Re-read the on-disk document so unrelated Codex CLI fields survive.
    ordered_json document;
    try {
      std::ifstream input(path);
      if (input) document = ordered_json::parse(input);
    } catch (const std::exception&) {
      document = ordered_json::object();
    }
    if (!document.is_object()) document = ordered_json::object();
    if (!document.contains("tokens") || !document["tokens"].is_object()) {
      document["tokens"] = ordered_json::object();
    }
    auto& tokens = document["tokens"];
    tokens["access_token"] = fresh_access;
    if (refreshed.contains("id_token") && refreshed["id_token"].is_string()) {
      tokens["id_token"] = refreshed["id_token"];
    } else if (!creds.id_token.empty() && !tokens.contains("id_token")) {
      tokens["id_token"] = creds.id_token;
    }
    if (refreshed.contains("refresh_token") &&
        refreshed["refresh_token"].is_string() &&
        !refreshed["refresh_token"].get<std::string>().empty()) {
      tokens["refresh_token"] = refreshed["refresh_token"];
    }
    if (tokens.value("account_id", "").empty()) {
      if (const auto claims = decode_jwt_payload(fresh_access)) {
        if (const auto account = jwt_account_id(*claims); !account.empty()) {
          tokens["account_id"] = account;
        }
      }
    }
    if (!creds.client_id.empty() && tokens.contains("oauth_provenance") &&
        tokens["oauth_provenance"].is_object()) {
      tokens["oauth_provenance"]["client_id"] = client_id;
    }
    document["last_refresh"] = utc_now_iso8601();

    if (!write_auth_document(path, document)) {
      LOG_ERROR("Unable to write refreshed Codex auth file: {}", path.string());
      return std::nullopt;
    }
    LOG_INFO("Codex OAuth token refreshed (expires_in={})",
             refreshed.value("expires_in", 0));
    return credentials_from_document(document);
  } catch (const std::exception& error) {
    LOG_ERROR("Unable to parse Codex OAuth refresh response: {}", error.what());
    return std::nullopt;
  }
}

}  // namespace codex
}  // namespace qcode
