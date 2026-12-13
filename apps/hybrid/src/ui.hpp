#pragma once

#include "player.hpp"
#include "sidecar.hpp"

#include <ftxui/component/component_base.hpp>
#include <ftxui/dom/elements.hpp>

#include <condition_variable>
#include <cstdint>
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

// Three-pane FTXUI front end over Sidecar and Player.
//
// Search runs on its own thread so the interface never blocks on the sidecar.
// Player callbacks and the search thread only post a Custom event; all shared
// UI state is read and written on the interface thread.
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
    void build();
    void start_services();
    void shutdown();

    bool handle_event(ftxui::Event event);
    ftxui::Element render();

    void sync_results();
    void submit_search();
    void play_selected();

    void search_loop(std::stop_token token);
    void tick_loop(std::stop_token token);

    void on_results(std::vector<Track> tracks, std::string error);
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
    int selected_{0};
    std::string status_;

    std::mutex results_mutex_;
    std::vector<Track> pending_tracks_;
    std::string pending_error_;
    std::uint64_t pending_version_{0};
    std::uint64_t seen_version_{0};

    std::mutex search_mutex_;
    std::condition_variable search_cv_;
    bool search_stop_{false};
    std::optional<std::string> search_request_;
    std::jthread search_thread_;
    std::jthread tick_thread_;
};

} // namespace sonit::hybrid
