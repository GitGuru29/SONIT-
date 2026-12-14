#pragma once

#include "player.hpp"
#include "sidecar.hpp"

#include <ftxui/component/component_base.hpp>
#include <ftxui/dom/elements.hpp>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace ftxui {
class ScreenInteractive;
struct Event;
} // namespace ftxui

namespace sonit::hybrid {

struct Playlist {
    std::string id;
    std::string name;
    int track_count = 0;
};

struct MprisState {
    bool active = false;
    std::string player;
    std::string status; // Playing, Paused, Stopped, Inactive
    std::string title;
    std::string artist;
    double position = 0.0;
    double duration = 0.0;
    std::string handoff_title;
    std::string handoff_artist;
    bool opening = false;
    std::string error;
};

// Three-pane FTXUI front end over Sidecar and Player.
//
// Supports both direct libmpv playback (Local / Subsonic / Jellyfin) and
// YouTube Music companion mode (Google OAuth + YouTube Data API v3 browsing
// with official browser/PWA handoff and Linux MPRIS playback control).
class Ui {
public:
    struct Options {
        std::string python = "python3";
        std::string backend = "backend.py";
        PlayerOptions player;
    };

    explicit Ui(Options options);
    ~Ui();

    Ui(const Ui&) = delete;
    Ui& operator=(const Ui&) = delete;

    // Blocks until the user exits. Returns a process exit code.
    int run();

private:
    enum class ListKind { Tracks, Playlists };

    struct ListRequest {
        enum class Type {
            InitAndBrowse,
            Search,
            Liked,
            Playlists,
            PlaylistTracks,
            GoogleLogin,
            GoogleLogout,
        };
        Type type = Type::Search;
        std::string query;
        std::string playlist_id;
        std::string heading;
    };

    struct ActionRequest {
        enum class Type { Handoff, MprisControl };
        Type type = Type::Handoff;
        Track track;
        std::string action;
    };

    void build();
    void start_services();
    void shutdown();

    bool handle_event(ftxui::Event event);
    ftxui::Element render();

    void sync_results();
    void enqueue_list_request(ListRequest request, std::string pending_status);
    void enqueue_action(ActionRequest request);
    void submit_search();
    void load_liked();
    void load_playlists();
    void start_google_login();
    void start_google_logout();
    void activate_selected();

    void search_loop(std::stop_token token);
    void action_loop(std::stop_token token);
    void mpris_loop(std::stop_token token);
    void tick_loop(std::stop_token token);

    void on_track_results(std::vector<Track> tracks, std::string heading,
                          std::string error);
    void on_playlist_results(std::vector<Playlist> playlists,
                             std::string error);
    void report_error(const std::string& message);
    void notify();

    Options options_;
    Sidecar sidecar_;
    Player player_;

    ftxui::ScreenInteractive* screen_{nullptr};
    ftxui::Component input_;
    ftxui::Component menu_;
    ftxui::Component root_;

    std::string query_;
    std::vector<std::string> menu_labels_;
    std::vector<Track> menu_tracks_;
    std::vector<Playlist> menu_playlists_;
    ListKind list_kind_{ListKind::Tracks};
    std::string list_heading_{"Library"};
    int selected_{0};
    std::string status_;

    std::atomic<bool> handoff_mpris_{false};
    std::mutex provider_mutex_;
    std::string provider_name_;
    std::string account_label_;

    std::mutex mpris_mutex_;
    MprisState mpris_state_;

    std::mutex results_mutex_;
    ListKind pending_kind_{ListKind::Tracks};
    std::vector<Track> pending_tracks_;
    std::vector<Playlist> pending_playlists_;
    std::string pending_heading_{"Library"};
    std::string pending_error_;
    bool pending_list_update_{false};
    std::uint64_t pending_version_{0};
    std::uint64_t seen_version_{0};

    std::mutex search_mutex_;
    std::condition_variable search_cv_;
    bool search_stop_{false};
    std::optional<ListRequest> search_request_;

    std::mutex action_mutex_;
    std::condition_variable action_cv_;
    bool action_stop_{false};
    std::deque<ActionRequest> action_queue_;

    std::jthread search_thread_;
    std::jthread action_thread_;
    std::jthread mpris_thread_;
    std::jthread tick_thread_;
};

} // namespace sonit::hybrid
