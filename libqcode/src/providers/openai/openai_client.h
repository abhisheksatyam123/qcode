#pragma once

#include <qcode/core/retry_policy.h>
#include <qcode/core/stream_options.h>
#include <qcode/providers/openai.h>
#include "providers/internal/base_provider_client.h"

#include <string>
#include <map>
#include <vector>

namespace qcode {
namespace openai {

class OpenAIClient : public providers::BaseProviderClient {
 public:
  explicit OpenAIClient(const std::string& api_key,
                        const std::string& base_url = "https://api.openai.com");

  explicit OpenAIClient(const std::string& api_key,
                        const std::string& base_url,
                        const retry::RetryConfig& retry_config);
  OpenAIClient(const std::string& api_key, const std::string& base_url,
               bool use_responses,
               const std::map<std::string, std::string>& headers);
  OpenAIClient(const std::string& api_key, const std::string& base_url,
               const CompatibleOptions& options);

  // Override only what's specific to OpenAI
  GenerateResult generate_text(const GenerateOptions& options) override;
  StreamResult stream_text(const StreamOptions& options) override;
  std::string provider_name() const override;
  std::vector<std::string> supported_models() const override;
  bool supports_model(const std::string& model_name) const override;
  std::string config_info() const override;
  std::string default_model() const override;
  bool supports_tool_streaming() const override;

  // Member access for testing
  const std::string& get_api_key() const { return config_.api_key; }
  const std::string& get_base_url() const { return config_.base_url; }
  const std::string& get_completions_path() const {
    return config_.completions_endpoint_path;
  }

 private:
  std::string wire_protocol_{"chat_completions"};
  bool codex_ = false;
};

}  // namespace openai
}  // namespace qcode
