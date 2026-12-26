#pragma once

#include <string>

#include <nlohmann/json.hpp>

namespace qcode {

// Fetches live subscription usage limits for the Antigravity, Codex,
// Anthropic, OpenCode Go, and OpenCode Zen providers. Results are cached
// briefly (30s) unless `refresh` is true. Provider failures are reported
// per-provider via `status`/`error` rather than throwing. OpenCode Zen has
// no queryable usage endpoint, so its entry is informational. OpenCode Go
// reads the rolling/weekly/monthly windows from
// `GET https://opencode.ai/inference/go/v1/usage` with the Go API key.
[[nodiscard]] nlohmann::json get_provider_limits(bool refresh = false);

}  // namespace qcode
