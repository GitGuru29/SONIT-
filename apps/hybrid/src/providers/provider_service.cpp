#include "provider_service.hpp"

#include "jellyfin_provider.hpp"
#include "local_provider.hpp"
#include "subsonic_provider.hpp"
#include "youtube_music_provider.hpp"

#include <stdexcept>

namespace sonit::hybrid {

std::unique_ptr<Provider> create_provider(const std::atomic<bool>* cancel) {
    std::string mode = to_lower(env_var("SONIT_PROVIDER"));
    if (mode.empty()) mode = "auto";

    if (mode == "local") {
        return std::make_unique<LocalProvider>();
    }
    if (mode == "subsonic" || mode == "navidrome") {
        return std::make_unique<SubsonicProvider>(cancel);
    }
    if (mode == "jellyfin") {
        return std::make_unique<JellyfinProvider>(cancel);
    }
    if (mode == "youtube_music" || mode == "ytmusic" || mode == "youtube") {
        return std::make_unique<YouTubeMusicProvider>(cancel);
    }
    if (mode != "auto") {
        throw std::invalid_argument(
            "unknown SONIT_PROVIDER '" + mode +
            "'; expected one of: auto, local, subsonic, navidrome, jellyfin, "
            "youtube_music");
    }

    if (!first_env({"SONIT_SUBSONIC_URL", "SONIT_NAVIDROME_URL"}).empty()) {
        return std::make_unique<SubsonicProvider>(cancel);
    }
    if (!env_var("SONIT_JELLYFIN_URL").empty()) {
        return std::make_unique<JellyfinProvider>(cancel);
    }

    std::error_code ec;
    const auto tok_path = default_google_token_path();
    const bool has_token_file = std::filesystem::is_regular_file(tok_path, ec);
    if (!env_var("SONIT_GOOGLE_TOKENS").empty()) {
        if (has_token_file) {
            return std::make_unique<YouTubeMusicProvider>(cancel);
        }
    } else if (env_var("SONIT_LIBRARY").empty() && has_token_file) {
        return std::make_unique<YouTubeMusicProvider>(cancel);
    }

    return std::make_unique<LocalProvider>();
}

ProviderService::ProviderService() { reload(); }

void ProviderService::cancel() { cancel_.store(true); }

void ProviderService::reset_cancel() { cancel_.store(false); }

void ProviderService::reload() {
    std::shared_ptr<Provider> next;
    std::string error;
    try {
        next = create_provider(&cancel_);
    } catch (const std::exception& exc) {
        error = redact_url(exc.what());
    }
    std::lock_guard lock(mutex_);
    provider_ = std::move(next);
    init_error_ = std::move(error);
}

std::shared_ptr<Provider> ProviderService::active_provider() const {
    std::lock_guard lock(mutex_);
    if (!provider_) {
        throw std::runtime_error(
            init_error_.empty() ? "provider failed to initialize"
                                : init_error_);
    }
    return provider_;
}

PingResult ProviderService::ping() { return active_provider()->ping(); }

std::vector<Track> ProviderService::search(const std::string& query,
                                           int limit) {
    return active_provider()->search(query, limit);
}

std::vector<Track> ProviderService::liked_songs(int limit) {
    return active_provider()->liked_songs(limit);
}

std::vector<Playlist> ProviderService::playlists() {
    return active_provider()->playlists();
}

std::vector<Track> ProviderService::playlist_tracks(
    const std::string& playlist_id, int limit) {
    return active_provider()->playlist_tracks(playlist_id, limit);
}

ResolveResult ProviderService::resolve(const std::string& track_id) {
    return active_provider()->resolve(track_id);
}

ResolveResult ProviderService::handoff(const std::string& track_id) {
    ResolveResult resolved = active_provider()->resolve(track_id);
    resolved.url = open_official_player(resolved.url);
    return resolved;
}

MprisStatus ProviderService::mpris_status() const { return mpris_.status(); }

std::string ProviderService::mpris_control(const std::string& action) const {
    return mpris_.control(action);
}

GoogleLoginResult ProviderService::google_login(
    bool open_browser, int timeout_seconds,
    const std::filesystem::path& explicit_secrets_path,
    std::function<void(const std::string&)> on_auth_url) {
    GoogleAuthManager manager(&cancel_, explicit_secrets_path);
    const auto result = manager.login_interactive(open_browser, timeout_seconds,
                                                  std::move(on_auth_url));
    auto ytm = std::make_shared<YouTubeMusicProvider>(&cancel_);
    {
        std::lock_guard lock(mutex_);
        provider_ = std::move(ytm);
        init_error_.clear();
    }
    return result;
}

bool ProviderService::google_logout() {
    GoogleAuthManager manager(&cancel_);
    const bool removed = manager.logout();
    reload();
    return removed;
}

GoogleAccountInfo ProviderService::google_status() const {
    GoogleAuthManager manager(&cancel_);
    return manager.account_info();
}

} // namespace sonit::hybrid

