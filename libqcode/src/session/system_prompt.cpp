#include <qcode/session/system_prompt.h>

#include <qcode/session/instructions.h>
#include <qcode/session/prompt_files.h>

#include <sstream>
#include <qcode/core/logger.h>
#include <qcode/generation/agent_mode.h>

namespace qcode {

std::string SystemPrompt::default_identity() {
  return load_prompt("orchestrator").text;
}

std::string SystemPrompt::normal_identity() {
  return load_prompt("normal").text;
}

std::string SystemPrompt::core_rules() {
  return load_prompt("core-rules").text;
}

// Identity followed by the shared rules block (core-rules.md). Kept out of
// default_identity()/normal_identity() so an override of those files stays
// exactly the file's text.
static std::string identity_with_core_rules(const std::string& identity) {
  return identity + "\n\n" + SystemPrompt::core_rules();
}

std::string SystemPrompt::build(const std::string& identity,
                                 const ToolConfig& tool_cfg) {
  return build(identity, tool_cfg, std::string());
}

std::string SystemPrompt::build(const std::string& identity,
                                 const ToolConfig& tool_cfg,
                                 const std::string& workspace) {
  std::ostringstream ss;
  ss << identity << "\n\n";
  ss << ToolCatalog::build_tool_section(tool_cfg);
  if (!workspace.empty()) {
    ss << format_instructions_section(load_instructions(workspace));
  }
  return ss.str();
}

std::string SystemPrompt::build_default(const ToolConfig& tool_cfg) {
  return build_default(tool_cfg, std::string());
}

std::string SystemPrompt::build_default(const ToolConfig& tool_cfg,
                                        const std::string& workspace) {
  LOG_DEBUG("SystemPrompt: build_default bash={} task={}", tool_cfg.enable_bash, tool_cfg.enable_task);
  return build(identity_with_core_rules(default_identity()), tool_cfg, workspace);
}

std::string SystemPrompt::build_for_mode(std::string_view agent_mode, bool vision) {
  return build_for_mode(agent_mode, vision, std::string());
}

std::string SystemPrompt::build_for_mode(std::string_view agent_mode, bool vision,
                                         const std::string& workspace) {
  if (normalize_agent_mode(agent_mode) == kAgentModeNormal) {
    return build(identity_with_core_rules(normal_identity()), ToolConfig::normal(vision),
                 workspace);
  }
  return build_default(ToolConfig::orchestrator(vision), workspace);
}

} // namespace qcode
