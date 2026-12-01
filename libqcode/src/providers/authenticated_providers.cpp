#include <qcode/providers/authenticated_providers.h>

#include <qcode/providers/antigravity.h>
#include <qcode/config/config.h>
#include <qcode/providers/registry.h>
#include <mutex>

namespace qcode {
namespace providers {

namespace {
std::once_flag g_authenticated_providers_registered;
}  // namespace

void register_authenticated_providers() {
  // Register exactly once, even if called from multiple generations or threads.
  std::call_once(g_authenticated_providers_registered, [] {
    register_core_providers();
    // Antigravity auth lives in the TUI (keyring + oauth token refresh), so it is
    // registered here rather than in the core registry.
    ProviderRegistry::instance().register_provider(
        "antigravity", [](const ProviderOptions& options) {
          std::string token = qcode::get_antigravity_token();
          if (token.empty()) {
            return ClientResolution::fail("Antigravity token failed.");
          }
          qcode::antigravity::Options client_options;
          client_options.base_url =
              options.base_url.empty()
                  ? "https://daily-cloudcode-pa.sandbox.googleapis.com/"
                    "v1internal"
                  : options.base_url;
          client_options.project_id = options.project_id;
          return ClientResolution{qcode::antigravity::create_client(token, client_options), ""};
        });
  });
}

}  // namespace providers
}  // namespace qcode
