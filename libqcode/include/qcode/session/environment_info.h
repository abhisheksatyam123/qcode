#pragma once

#include <string>

namespace qcode {

// Returns a short Markdown block describing the runtime environment
// (date at day granularity, OS, workspace path, and cached git status).
// Safe to call on non-git directories or when git is unavailable.
std::string environment_block(const std::string& workspace);

}  // namespace qcode
