#pragma once

#include <string>
#include <string_view>

#include <qcode/tools/tool_catalog.h>

namespace qcode {

// ── System prompt builder ──
// Mirrors opencode's _shared/base.md pattern: identity + values + tool contract.

class SystemPrompt {
 public:
  // Default identity prompt (opencode _shared/base.md style): the
  // orchestrator, which delegates to subagents.
  static std::string default_identity();

  // Normal mode identity: one agent that does the work itself.
  static std::string normal_identity();

  // The shared rules block (core-rules.md). build_default and build_for_mode
  // append it after the identity; the identity getters return the file alone.
  static std::string core_rules();

  // Build the full system prompt with tool descriptions injected.
  // The workspace overloads also append the user/project instructions
  // (session/instructions.h); an empty workspace keeps the old output.
  static std::string build(const std::string& identity,
                           const ToolConfig& tool_cfg = {});
  static std::string build(const std::string& identity, const ToolConfig& tool_cfg,
                           const std::string& workspace);

  // Build with default identity
  static std::string build_default(const ToolConfig& tool_cfg = {});
  static std::string build_default(const ToolConfig& tool_cfg,
                                   const std::string& workspace);

  // The system prompt of an agent mode (see generation/agent_mode.h):
  // normal -> normal identity, bash (+ image) only; orchestrator and
  // anything else -> default identity with the task tool.
  static std::string build_for_mode(std::string_view agent_mode, bool vision = false);
  static std::string build_for_mode(std::string_view agent_mode, bool vision,
                                    const std::string& workspace);
};

} // namespace qcode
