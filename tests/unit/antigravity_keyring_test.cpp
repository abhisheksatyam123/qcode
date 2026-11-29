// I1: the Antigravity OAuth token falls back to the GNOME keyring when the
// plaintext token file is missing. The hermetic test never touches the real
// keyring (QCODE_DISABLE_KEYRING=1). The live test runs only with
// QCODE_KEYRING_LIVE_TEST=1 and prints no token contents.
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>

#include <sys/stat.h>
#include <unistd.h>

#include <gtest/gtest.h>

#include <qcode/config/config.h>

namespace {

namespace fs = std::filesystem;

class EnvOverride {
 public:
  EnvOverride(const char* name, const char* value) : name_(name) {
    if (const char* old = std::getenv(name)) {
      old_ = old;
      had_old_ = true;
    }
    if (value != nullptr) {
      setenv(name, value, 1);
    } else {
      unsetenv(name);
    }
  }
  ~EnvOverride() {
    if (had_old_) {
      setenv(name_.c_str(), old_.c_str(), 1);
    } else {
      unsetenv(name_.c_str());
    }
  }

 private:
  std::string name_;
  std::string old_;
  bool had_old_ = false;
};

fs::path make_temp_home(const char* tag) {
  auto dir = fs::temp_directory_path() /
             (std::string("qcode-keyring-") + tag + "-" + std::to_string(getpid()));
  std::error_code ec;
  fs::remove_all(dir, ec);
  fs::create_directories(dir);
  return dir;
}

}  // namespace

TEST(AntigravityKeyringTest, MissingFileWithKeyringDisabledReturnsEmpty) {
  const auto home = make_temp_home("disabled");
  EnvOverride home_env("HOME", home.c_str());
  EnvOverride api_env("ANTIGRAVITY_API_KEY", nullptr);
  EnvOverride file_env("ANTIGRAVITY_TOKEN_FILE", nullptr);
  EnvOverride disable_env("QCODE_DISABLE_KEYRING", "1");

  EXPECT_EQ(qcode::get_antigravity_token(), "");
  EXPECT_FALSE(fs::exists(
      home / ".gemini/antigravity-cli/antigravity-oauth-token"));

  std::error_code ec;
  fs::remove_all(home, ec);
}

TEST(AntigravityKeyringTest, LiveKeyringRestoresTokenFile) {
  const char* live = std::getenv("QCODE_KEYRING_LIVE_TEST");
  if (live == nullptr || std::string(live) != "1") {
    GTEST_SKIP() << "set QCODE_KEYRING_LIVE_TEST=1 to read the real keyring";
  }
  const auto home = make_temp_home("live");
  EnvOverride home_env("HOME", home.c_str());
  EnvOverride api_env("ANTIGRAVITY_API_KEY", nullptr);
  EnvOverride file_env("ANTIGRAVITY_TOKEN_FILE", nullptr);
  EnvOverride disable_env("QCODE_DISABLE_KEYRING", nullptr);

  const auto token = qcode::get_antigravity_token();
  const auto path = home / ".gemini/antigravity-cli/antigravity-oauth-token";
  const bool exists = fs::exists(path);
  struct stat st {};
  const bool mode_0600 =
      exists && ::stat(path.c_str(), &st) == 0 && (st.st_mode & 0777) == 0600;
  std::printf("live keyring: token_length=%zu file_exists=%d mode_0600=%d\n",
              token.size(), static_cast<int>(exists),
              static_cast<int>(mode_0600));

  EXPECT_FALSE(token.empty());
  EXPECT_TRUE(exists);
  EXPECT_TRUE(mode_0600);

  std::error_code ec;
  fs::remove_all(home, ec);
}
