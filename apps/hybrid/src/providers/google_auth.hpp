#pragma once

#include "common.hpp"

#include <nlohmann/json.hpp>

#include <atomic>
#include <filesystem>
#include <functional>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace sonit::hybrid {

std::filesystem::path default_google_token_path();
std::filesystem::path default_google_client_secrets_path();
std::vector<std::filesystem::path> system_google_client_secrets_paths();

std::pair<std::string, std::string> load_google_client_config(
    const std::filesystem::path& explicit_secrets_path = {});

class GoogleAuthManager {
public:
    explicit GoogleAuthManager(
        const std::atomic<bool>* cancel = nullptr,
        std::filesystem::path explicit_secrets_path = {});

    bool has_tokens() const;
    std::filesystem::path token_path() const { return token_path_; }
    GoogleAccountInfo account_info();

    std::string get_access_token(bool force_refresh = false);

    GoogleLoginResult login_interactive(
        bool open_browser = true,
        int timeout_seconds = 180,
        std::function<void(const std::string&)> on_auth_url = {});

    bool logout();

private:
    nlohmann::json load_tokens_locked() const;
    nlohmann::json post_token(
        const std::vector<std::pair<std::string, std::string>>& form);
    nlohmann::json fetch_userinfo(const std::string& access_token);
    std::pair<std::string, std::string> credentials_for_refresh(
        const nlohmann::json& tokens) const;

    const std::atomic<bool>* cancel_{nullptr};
    std::filesystem::path token_path_;
    std::filesystem::path explicit_secrets_path_;
    std::string auth_url_;
    std::string token_url_;
    std::string userinfo_url_;
    long timeout_{15};
    bool insecure_tls_{false};

    std::mutex mutex_;
    nlohmann::json tokens_;
    bool tokens_loaded_{false};
};

} // namespace sonit::hybrid

