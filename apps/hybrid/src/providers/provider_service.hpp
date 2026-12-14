#pragma once

#include "common.hpp"
#include "google_auth.hpp"
#include "mpris.hpp"
#include "provider.hpp"

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace sonit::hybrid {

std::unique_ptr<Provider> create_provider(
    const std::atomic<bool>* cancel = nullptr);

// Thread-safe in-process provider + MPRIS + Google OAuth facade.
// Supports instant cancellation of in-flight HTTP / OAuth calls via cancel().
class ProviderService {
public:
    ProviderService();

    void cancel();
    void reset_cancel();
    void reload();

    PingResult ping();
    std::vector<Track> search(const std::string& query, int limit = 50);
    std::vector<Track> liked_songs(int limit = 50);
    std::vector<Playlist> playlists();
    std::vector<Track> playlist_tracks(const std::string& playlist_id,
                                       int limit = 200);
    ResolveResult resolve(const std::string& track_id);

    // Official YouTube Music browser/PWA handoff & Linux MPRIS control.
    ResolveResult handoff(const std::string& track_id);
    MprisStatus mpris_status() const;
    std::string mpris_control(const std::string& action) const;

    // Live Google OAuth sign-in/out with hot provider switching.
    GoogleLoginResult google_login(
        bool open_browser = true, int timeout_seconds = 180,
        const std::filesystem::path& explicit_secrets_path = {},
        std::function<void(const std::string&)> on_auth_url = {});
    bool google_logout();
    GoogleAccountInfo google_status() const;

private:
    std::shared_ptr<Provider> active_provider() const;

    std::atomic<bool> cancel_{false};
    mutable std::mutex mutex_;
    std::shared_ptr<Provider> provider_;
    std::string init_error_;
    MprisController mpris_;
};

} // namespace sonit::hybrid

