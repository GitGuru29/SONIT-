#pragma once

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sonit::hybrid {

struct Track {
    std::string id;
    std::string title;
    std::string artist;
    std::string album;
    int duration = 0;
    std::string url;
};

struct Playlist {
    std::string id;
    std::string name;
    int track_count = 0;
};

struct PingResult {
    bool pong = true;
    std::string provider;
    std::string playback_mode = "mpv"; // "mpv" or "handoff_mpris"
    std::string detail;                // server URL or local library path
    std::string account;               // signed-in Google email/channel
    std::string channel;
    std::string version;
    int tracks = 0;
};

struct ResolveResult {
    std::string url;
    std::string title;
    std::string mode = "stream"; // "stream" or "handoff"
};

struct MprisStatus {
    bool available = false;
    bool active = false;
    std::string player;
    std::string status = "Inactive";
    std::string title;
    std::string artist;
    double position = 0.0;
    double duration = 0.0;
};

struct GoogleLoginResult {
    bool authenticated = false;
    std::string email;
    std::string name;
    std::string token_path;
};

struct GoogleAccountInfo {
    bool has_tokens = false;
    std::string email;
    std::string name;
    double expires_at = 0.0;
    bool has_refresh_token = false;
    std::string token_path;
};

std::string env_var(const char* name);
std::optional<std::string> env_var_opt(const char* name);
std::string first_env(std::initializer_list<const char*> names);
std::string trim(std::string_view input);
std::string to_lower(std::string_view input);
std::vector<std::string> split_whitespace(std::string_view input);
std::vector<std::string> split_command(std::string_view input);

std::string url_encode(std::string_view value);
std::string build_query(
    const std::vector<std::pair<std::string, std::string>>& params);
std::string redact_url(std::string_view text);
std::string validate_remote_id(std::string_view value,
                               std::string_view kind = "id");
std::string normalize_http_base_url(std::string_view raw,
                                    std::string_view label,
                                    std::string_view strip_suffix = {});

int clamp_limit(int value, int maximum = 200);
long parse_timeout_seconds(long default_seconds = 15);
bool insecure_tls_enabled();

std::filesystem::path expand_user(std::string_view raw);
std::filesystem::path default_config_dir();

} // namespace sonit::hybrid

