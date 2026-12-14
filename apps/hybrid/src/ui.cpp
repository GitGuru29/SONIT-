#include "ui.hpp"

#include <ftxui/component/component.hpp>
#include <ftxui/component/component_options.hpp>
#include <ftxui/component/event.hpp>
#include <ftxui/component/screen_interactive.hpp>
#include <ftxui/screen/color.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <utility>

namespace sonit::hybrid {
namespace {

std::string format_time(double seconds) {
    if (!std::isfinite(seconds) || seconds < 0.0) seconds = 0.0;
    const auto total = static_cast<int>(seconds + 0.5);
    char buffer[32];
    std::snprintf(buffer, sizeof buffer, "%d:%02d", total / 60, total % 60);
    return buffer;
}

double progress_of(double position, double duration) {
    if (duration <= 0.0 || !std::isfinite(duration)) return 0.0;
    return std::clamp(position / duration, 0.0, 1.0);
}

std::string provider_badge(const std::string& provider,
                           const std::string& account) {
    if (provider == "youtube_music") {
        if (!account.empty()) return "[YT Music: " + account + "]";
        return "[YT Music]";
    }
    if (provider == "subsonic") return "[Subsonic]";
    if (provider == "jellyfin") return "[Jellyfin]";
    if (provider == "local") return "[Local]";
    return {};
}

std::vector<Track> parse_tracks(const nlohmann::json& reply) {
    std::vector<Track> tracks;
    if (!reply.is_array()) return tracks;
    tracks.reserve(reply.size());
    for (const auto& item : reply) {
        tracks.push_back({item.value("id", std::string{}),
                          item.value("title", std::string{}),
                          item.value("artist", std::string{})});
    }
    return tracks;
}

} // namespace

Ui::Ui(Options options)
    : options_(std::move(options)),
      sidecar_({options_.python, options_.backend}),
      player_(&sidecar_, options_.player) {}

Ui::~Ui() { shutdown(); }

int Ui::run() {
    auto screen = ftxui::ScreenInteractive::Fullscreen();
    screen_ = &screen;
    build();

    try {
        start_services();
        enqueue_list_request({ListRequest::Type::InitAndBrowse, "", "", ""},
                             "Connecting...");
        screen.Loop(root_);
    } catch (...) {
        shutdown();
        screen_ = nullptr;
        throw;
    }

    shutdown();
    screen_ = nullptr;
    return 0;
}

void Ui::build() {
    ftxui::InputOption input_option = ftxui::InputOption::Default();
    input_option.placeholder = "Search library or YouTube Music";
    input_option.multiline = false;
    input_option.on_enter = [this] { submit_search(); };
    input_ = ftxui::Input(&query_, input_option);

    ftxui::MenuOption menu_option = ftxui::MenuOption::Vertical();
    menu_option.entries = &menu_labels_;
    menu_option.selected = &selected_;
    menu_option.on_enter = [this] { activate_selected(); };
    menu_ = ftxui::Menu(menu_option);

    // Menu is first so browsing works immediately; "/" jumps to the input.
    auto container = ftxui::Container::Vertical({menu_, input_});
    auto catcher = ftxui::CatchEvent(
        container, [this](ftxui::Event event) {
            return handle_event(std::move(event));
        });
    root_ = ftxui::Renderer(catcher, [this] { return render(); });
}

void Ui::start_services() {
    sidecar_.start();
    player_.start();

    player_.set_on_track_started([this](const Track&) { notify(); });
    player_.set_on_finished([this] { notify(); });
    player_.set_on_error(
        [this](const std::string& message) { report_error(message); });
    player_.set_on_prefetched([this](const Track&) {});

    {
        std::lock_guard lock(search_mutex_);
        search_stop_ = false;
    }
    {
        std::lock_guard lock(action_mutex_);
        action_stop_ = false;
    }

    search_thread_ =
        std::jthread([this](std::stop_token token) { search_loop(token); });
    action_thread_ =
        std::jthread([this](std::stop_token token) { action_loop(token); });
    mpris_thread_ =
        std::jthread([this](std::stop_token token) { mpris_loop(token); });
    tick_thread_ =
        std::jthread([this](std::stop_token token) { tick_loop(token); });
}

void Ui::shutdown() {
    // Stop the ticker and MPRIS poller first: they inspect player/sidecar state.
    if (tick_thread_.joinable()) tick_thread_.request_stop();
    if (tick_thread_.joinable()) tick_thread_.join();

    if (mpris_thread_.joinable()) mpris_thread_.request_stop();

    player_.set_on_track_started({});
    player_.set_on_finished({});
    player_.set_on_error({});
    player_.set_on_prefetched({});

    // Stopping the sidecar first fails any in-flight search, load, prefetch,
    // handoff, or MPRIS call immediately so joining threads cannot hang.
    sidecar_.stop();
    player_.stop();

    if (mpris_thread_.joinable()) mpris_thread_.join();

    {
        std::lock_guard lock(action_mutex_);
        action_stop_ = true;
        action_queue_.clear();
    }
    action_cv_.notify_all();
    if (action_thread_.joinable()) action_thread_.join();

    {
        std::lock_guard lock(search_mutex_);
        search_stop_ = true;
    }
    search_cv_.notify_all();
    if (search_thread_.joinable()) search_thread_.join();
}

void Ui::search_loop(std::stop_token token) {
    while (!token.stop_requested()) {
        ListRequest request;
        {
            std::unique_lock lock(search_mutex_);
            search_cv_.wait(lock, [this, &token] {
                return search_stop_ || search_request_.has_value() ||
                       token.stop_requested();
            });
            if (search_stop_ || token.stop_requested()) return;
            request = std::move(*search_request_);
            search_request_.reset();
        }

        if (request.type == ListRequest::Type::InitAndBrowse) {
            std::string heading = "Library";
            try {
                const nlohmann::json ping = sidecar_.request({{"cmd", "ping"}});
                const std::string provider =
                    ping.value("provider", std::string{});
                const std::string account =
                    ping.value("account", std::string{});
                const bool handoff =
                    ping.value("playback_mode", std::string{}) ==
                    "handoff_mpris";
                {
                    std::lock_guard lock(provider_mutex_);
                    provider_name_ = provider;
                    account_label_ = account;
                }
                handoff_mpris_.store(handoff);
                if (provider == "youtube_music") heading = "Liked Songs";
                notify();
            } catch (const std::exception& failure) {
                on_track_results({}, heading, failure.what());
                continue;
            }

            try {
                const nlohmann::json reply = sidecar_.request(
                    {{"cmd", "search"}, {"query", ""}, {"limit", 200}});
                if (reply.is_array()) {
                    on_track_results(parse_tracks(reply), heading, {});
                } else {
                    on_track_results({}, heading, "unexpected search reply");
                }
            } catch (const std::exception& failure) {
                on_track_results({}, heading, failure.what());
            }
            continue;
        }

        if (request.type == ListRequest::Type::GoogleLogin) {
            try {
                const nlohmann::json login = sidecar_.request(
                    {{"cmd", "google_login"}, {"timeout", 180}},
                    std::chrono::seconds(185));
                const std::string provider =
                    login.value("provider", std::string{"youtube_music"});
                const std::string email = login.value("email", std::string{});
                const std::string name = login.value("name", std::string{});
                const std::string account = !email.empty() ? email : name;
                const bool handoff =
                    login.value("playback_mode", std::string{}) ==
                    "handoff_mpris";
                player_.clear();
                {
                    std::lock_guard lock(provider_mutex_);
                    provider_name_ = provider;
                    account_label_ = account;
                }
                {
                    std::lock_guard lock(mpris_mutex_);
                    mpris_state_ = MprisState{};
                }
                handoff_mpris_.store(handoff);
                notify();

                const nlohmann::json reply = sidecar_.request(
                    {{"cmd", "search"}, {"query", ""}, {"limit", 200}});
                if (reply.is_array()) {
                    on_track_results(parse_tracks(reply), "Liked Songs", {});
                } else {
                    on_track_results({}, "Liked Songs",
                                     "unexpected liked songs reply");
                }
            } catch (const std::exception& failure) {
                report_error(failure.what());
            }
            continue;
        }

        if (request.type == ListRequest::Type::GoogleLogout) {
            try {
                sidecar_.request({{"cmd", "google_logout"}});
                {
                    std::lock_guard lock(mpris_mutex_);
                    mpris_state_ = MprisState{};
                }
                handoff_mpris_.store(false);

                const nlohmann::json ping = sidecar_.request({{"cmd", "ping"}});
                const std::string provider =
                    ping.value("provider", std::string{});
                const std::string account =
                    ping.value("account", std::string{});
                const bool handoff =
                    ping.value("playback_mode", std::string{}) ==
                    "handoff_mpris";
                {
                    std::lock_guard lock(provider_mutex_);
                    provider_name_ = provider;
                    account_label_ = account;
                }
                handoff_mpris_.store(handoff);
                notify();

                const nlohmann::json reply = sidecar_.request(
                    {{"cmd", "search"}, {"query", ""}, {"limit", 200}});
                if (reply.is_array()) {
                    on_track_results(parse_tracks(reply), "Library", {});
                } else {
                    on_track_results({}, "Library", "unexpected search reply");
                }
            } catch (const std::exception& failure) {
                report_error(failure.what());
            }
            continue;
        }

        if (request.type == ListRequest::Type::Playlists) {
            std::vector<Playlist> playlists;
            std::string error;
            try {
                const nlohmann::json reply =
                    sidecar_.request({{"cmd", "playlists"}});
                if (reply.is_array()) {
                    for (const auto& item : reply) {
                        playlists.push_back(
                            {item.value("id", std::string{}),
                             item.value("name", std::string{}),
                             item.value("track_count", 0)});
                    }
                } else {
                    error = "unexpected playlists reply";
                }
            } catch (const std::exception& failure) {
                error = failure.what();
            }
            on_playlist_results(std::move(playlists), std::move(error));
            continue;
        }

        std::vector<Track> tracks;
        std::string error;
        std::string heading = request.heading;
        try {
            nlohmann::json reply;
            if (request.type == ListRequest::Type::Liked) {
                reply = sidecar_.request({{"cmd", "liked"}, {"limit", 200}});
                if (heading.empty()) {
                    heading = handoff_mpris_.load() ? "Liked Songs" : "Library";
                }
            } else if (request.type == ListRequest::Type::PlaylistTracks) {
                reply = sidecar_.request({{"cmd", "playlist_tracks"},
                                          {"id", request.playlist_id},
                                          {"limit", 200}});
            } else {
                reply = sidecar_.request({{"cmd", "search"},
                                          {"query", request.query},
                                          {"limit", 200}});
                if (heading.empty()) {
                    if (!request.query.empty()) {
                        heading = "Search: " + request.query;
                    } else {
                        heading =
                            handoff_mpris_.load() ? "Liked Songs" : "Library";
                    }
                }
            }

            if (reply.is_array()) {
                tracks = parse_tracks(reply);
            } else {
                error = "unexpected track list reply";
            }
        } catch (const std::exception& failure) {
            error = failure.what();
        }
        on_track_results(std::move(tracks), std::move(heading),
                         std::move(error));
    }
}

void Ui::action_loop(std::stop_token token) {
    while (!token.stop_requested()) {
        ActionRequest request;
        {
            std::unique_lock lock(action_mutex_);
            action_cv_.wait(lock, [this, &token] {
                return action_stop_ || !action_queue_.empty() ||
                       token.stop_requested();
            });
            if (action_stop_ || token.stop_requested()) return;
            request = std::move(action_queue_.front());
            action_queue_.pop_front();
        }

        if (request.type == ActionRequest::Type::Handoff) {
            {
                std::lock_guard lock(mpris_mutex_);
                mpris_state_.handoff_title = request.track.title;
                mpris_state_.handoff_artist = request.track.artist;
                mpris_state_.opening = true;
                mpris_state_.error.clear();
            }
            notify();

            try {
                sidecar_.request(
                    {{"cmd", "handoff"}, {"id", request.track.id}});
                {
                    std::lock_guard lock(mpris_mutex_);
                    mpris_state_.opening = false;
                }
            } catch (const std::exception& failure) {
                std::lock_guard lock(mpris_mutex_);
                mpris_state_.opening = false;
                mpris_state_.error = failure.what();
            }
            notify();
        } else if (request.type == ActionRequest::Type::MprisControl) {
            try {
                sidecar_.request(
                    {{"cmd", "mpris_control"}, {"action", request.action}});
                {
                    std::lock_guard lock(mpris_mutex_);
                    mpris_state_.error.clear();
                }
            } catch (const std::exception& failure) {
                std::lock_guard lock(mpris_mutex_);
                mpris_state_.error = failure.what();
            }
            notify();
        }
    }
}

void Ui::mpris_loop(std::stop_token token) {
    using namespace std::chrono_literals;
    while (!token.stop_requested()) {
        for (int i = 0; i < 10 && !token.stop_requested(); ++i)
            std::this_thread::sleep_for(50ms);
        if (token.stop_requested()) break;
        if (!handoff_mpris_.load()) continue;

        try {
            const nlohmann::json reply = sidecar_.request(
                {{"cmd", "mpris_status"}}, std::chrono::seconds(3));
            if (reply.is_object()) {
                std::lock_guard lock(mpris_mutex_);
                mpris_state_.active = reply.value("active", false);
                mpris_state_.player = reply.value("player", std::string{});
                mpris_state_.status =
                    reply.value("status", std::string{"Inactive"});
                mpris_state_.title = reply.value("title", std::string{});
                mpris_state_.artist = reply.value("artist", std::string{});
                mpris_state_.position = reply.value("position", 0.0);
                mpris_state_.duration = reply.value("duration", 0.0);
                if (mpris_state_.active) mpris_state_.opening = false;
            }
            notify();
        } catch (const std::exception&) {
            // Sidecar stopped or transient timeout; loop checks stop_requested.
        }
    }
}

void Ui::tick_loop(std::stop_token token) {
    using namespace std::chrono_literals;
    while (!token.stop_requested()) {
        for (int i = 0; i < 5 && !token.stop_requested(); ++i)
            std::this_thread::sleep_for(50ms);
        if (token.stop_requested()) break;
        if (handoff_mpris_.load()) continue;
        const PlayerState current = player_.state();
        if (current.playing || current.loading) notify();
    }
}

void Ui::on_track_results(std::vector<Track> tracks, std::string heading,
                          std::string error) {
    {
        std::lock_guard lock(results_mutex_);
        pending_kind_ = ListKind::Tracks;
        pending_tracks_ = std::move(tracks);
        pending_heading_ = std::move(heading);
        pending_error_ = std::move(error);
        pending_list_update_ = true;
        ++pending_version_;
    }
    notify();
}

void Ui::on_playlist_results(std::vector<Playlist> playlists,
                             std::string error) {
    {
        std::lock_guard lock(results_mutex_);
        pending_kind_ = ListKind::Playlists;
        pending_playlists_ = std::move(playlists);
        pending_heading_ = "Playlists";
        pending_error_ = std::move(error);
        pending_list_update_ = true;
        ++pending_version_;
    }
    notify();
}

void Ui::report_error(const std::string& message) {
    {
        std::lock_guard lock(results_mutex_);
        pending_error_ = message;
        pending_list_update_ = false;
        ++pending_version_;
    }
    notify();
}

void Ui::notify() {
    if (screen_) screen_->PostEvent(ftxui::Event::Custom);
}

void Ui::sync_results() {
    ListKind kind = ListKind::Tracks;
    std::vector<Track> tracks;
    std::vector<Playlist> playlists;
    std::string heading;
    std::string error;
    bool list_update = false;
    {
        std::lock_guard lock(results_mutex_);
        if (pending_version_ == seen_version_) return;
        kind = pending_kind_;
        list_update = pending_list_update_;
        if (list_update) {
            tracks = pending_tracks_;
            playlists = pending_playlists_;
            heading = pending_heading_;
        }
        error = pending_error_;
        seen_version_ = pending_version_;
    }

    if (list_update) {
        list_kind_ = kind;
        list_heading_ = heading.empty() ? "Library" : std::move(heading);
        menu_labels_.clear();

        if (kind == ListKind::Playlists) {
            menu_playlists_ = std::move(playlists);
            menu_labels_.reserve(menu_playlists_.size());
            for (const auto& playlist : menu_playlists_) {
                std::string label = playlist.name;
                if (playlist.track_count > 0) {
                    label += "  (" + std::to_string(playlist.track_count) + ")";
                }
                menu_labels_.push_back(std::move(label));
            }
            selected_ = 0;
            if (!error.empty()) {
                status_ = error;
            } else {
                status_ = std::to_string(menu_playlists_.size()) +
                          (menu_playlists_.size() == 1 ? " playlist"
                                                       : " playlists");
            }
        } else {
            menu_tracks_ = std::move(tracks);
            menu_labels_.reserve(menu_tracks_.size());
            for (const auto& track : menu_tracks_) {
                std::string label = track.title;
                if (!track.artist.empty()) label += "  -  " + track.artist;
                menu_labels_.push_back(std::move(label));
            }
            selected_ = 0;
            if (!error.empty()) {
                status_ = error;
            } else {
                status_ = std::to_string(menu_tracks_.size()) +
                          (menu_tracks_.size() == 1 ? " track" : " tracks");
            }
        }
    } else if (!error.empty()) {
        status_ = error;
    }
}

void Ui::enqueue_list_request(ListRequest request, std::string pending_status) {
    {
        std::lock_guard lock(search_mutex_);
        search_request_ = std::move(request);
    }
    status_ = std::move(pending_status);
    search_cv_.notify_one();
    notify();
}

void Ui::enqueue_action(ActionRequest request) {
    {
        std::lock_guard lock(action_mutex_);
        if (action_queue_.size() >= 8) action_queue_.pop_front();
        action_queue_.push_back(std::move(request));
    }
    action_cv_.notify_one();
}

void Ui::submit_search() {
    enqueue_list_request({ListRequest::Type::Search, query_, "", ""},
                         "Searching...");
}

void Ui::load_liked() {
    enqueue_list_request({ListRequest::Type::Liked, "", "", ""},
                         "Loading liked...");
}

void Ui::load_playlists() {
    enqueue_list_request({ListRequest::Type::Playlists, "", "", "Playlists"},
                         "Loading playlists...");
}

void Ui::start_google_login() {
    enqueue_list_request({ListRequest::Type::GoogleLogin, "", "", ""},
                         "Signing in with Google (check browser)...");
}

void Ui::start_google_logout() {
    enqueue_list_request({ListRequest::Type::GoogleLogout, "", "", ""},
                         "Signing out of Google...");
}

void Ui::activate_selected() {
    if (selected_ < 0) return;
    const auto index = static_cast<std::size_t>(selected_);

    if (list_kind_ == ListKind::Playlists) {
        if (index >= menu_playlists_.size()) return;
        const Playlist& chosen = menu_playlists_[index];
        enqueue_list_request(
            {ListRequest::Type::PlaylistTracks, "", chosen.id,
             "Playlist: " + chosen.name},
            "Loading playlist...");
        return;
    }

    if (index >= menu_tracks_.size()) return;
    if (handoff_mpris_.load()) {
        enqueue_action({ActionRequest::Type::Handoff, menu_tracks_[index], ""});
        return;
    }

    player_.set_queue(menu_tracks_, index);
    notify();
}

bool Ui::handle_event(ftxui::Event event) {
    sync_results();

    if (event == ftxui::Event::CtrlC) {
        if (screen_) screen_->Exit();
        return true;
    }
    if (event == ftxui::Event::Custom) return false;

    const bool typing = input_ && input_->Focused();
    if (typing) {
        if (event == ftxui::Event::Escape) {
            if (menu_) menu_->TakeFocus();
            return true;
        }
        // Everything else, including Enter and Space, belongs to the input.
        return false;
    }

    if (event == ftxui::Event::Character(' ')) {
        if (handoff_mpris_.load()) {
            enqueue_action(
                {ActionRequest::Type::MprisControl, {}, "play_pause"});
        } else {
            player_.toggle();
        }
        return true;
    }
    if (event == ftxui::Event::Character('n')) {
        if (handoff_mpris_.load()) {
            enqueue_action({ActionRequest::Type::MprisControl, {}, "next"});
        } else {
            player_.next();
            notify();
        }
        return true;
    }
    if (event == ftxui::Event::Character('b')) {
        if (handoff_mpris_.load()) {
            enqueue_action({ActionRequest::Type::MprisControl, {}, "previous"});
        } else {
            player_.previous();
            notify();
        }
        return true;
    }
    if (event == ftxui::Event::Character('p')) {
        load_playlists();
        return true;
    }
    if (event == ftxui::Event::Character('l')) {
        load_liked();
        return true;
    }
    if (event == ftxui::Event::Character('g')) {
        start_google_login();
        return true;
    }
    if (event == ftxui::Event::Character('G')) {
        start_google_logout();
        return true;
    }
    if (event == ftxui::Event::Character('/')) {
        if (input_) input_->TakeFocus();
        return true;
    }
    if (event == ftxui::Event::Character('q')) {
        if (screen_) screen_->Exit();
        return true;
    }
    if (event == ftxui::Event::Escape) {
        if (input_) input_->TakeFocus();
        return true;
    }
    return false;
}

ftxui::Element Ui::render() {
    sync_results();

    std::string provider;
    std::string account;
    {
        std::lock_guard lock(provider_mutex_);
        provider = provider_name_;
        account = account_label_;
    }
    const bool handoff = handoff_mpris_.load();
    const std::string badge = provider_badge(provider, account);

    ftxui::Elements header_parts = {
        ftxui::text("SONIT") | ftxui::bold | ftxui::color(ftxui::Color::Gold1),
    };
    if (!badge.empty()) {
        header_parts.push_back(ftxui::text(" "));
        header_parts.push_back(ftxui::text(badge) | ftxui::dim);
    }
    header_parts.push_back(ftxui::text("  "));
    header_parts.push_back(input_->Render() | ftxui::flex);
    auto header = ftxui::hbox(std::move(header_parts)) | ftxui::border;

    ftxui::Elements library_rows;
    library_rows.push_back(ftxui::hbox({
        ftxui::text(list_heading_) | ftxui::bold,
        ftxui::filler(),
        ftxui::text(status_) | ftxui::dim,
    }));
    library_rows.push_back(ftxui::separator());
    library_rows.push_back(menu_->Render() | ftxui::vscroll_indicator |
                           ftxui::frame | ftxui::flex);
    if (menu_labels_.empty()) {
        library_rows.push_back(
            ftxui::text("No items. Press / to search, l for liked, p for playlists.") |
            ftxui::dim);
    }
    auto library = ftxui::vbox(std::move(library_rows)) | ftxui::border |
                   ftxui::flex;

    ftxui::Element right_panel;
    ftxui::Element now_playing;

    if (handoff) {
        MprisState mpris;
        {
            std::lock_guard lock(mpris_mutex_);
            mpris = mpris_state_;
        }

        ftxui::Elements companion_rows;
        companion_rows.push_back(
            ftxui::text("YT Music Companion") | ftxui::bold);
        companion_rows.push_back(ftxui::separator());
        companion_rows.push_back(
            ftxui::text("Account: " + (account.empty() ? "Google" : account)));
        companion_rows.push_back(ftxui::text(
            "MPRIS:   " +
            (mpris.active ? mpris.player : std::string("Waiting for player"))));
        companion_rows.push_back(ftxui::separator());
        companion_rows.push_back(
            ftxui::text("Enter: open in YT Music") | ftxui::dim);
        companion_rows.push_back(
            ftxui::text("Space: play/pause (MPRIS)") | ftxui::dim);
        companion_rows.push_back(
            ftxui::text("n / b: next / prev") | ftxui::dim);
        companion_rows.push_back(
            ftxui::text("l / p: liked / playlists") | ftxui::dim);
        companion_rows.push_back(
            ftxui::text("G: sign out of Google") | ftxui::dim);
        right_panel = ftxui::vbox(std::move(companion_rows)) | ftxui::border |
                      ftxui::size(ftxui::WIDTH, ftxui::EQUAL, 36);

        std::string title = mpris.active && !mpris.title.empty()
                                ? mpris.title
                                : mpris.handoff_title;
        std::string artist = mpris.active && !mpris.artist.empty()
                                 ? mpris.artist
                                 : mpris.handoff_artist;
        std::string status = "Idle";
        ftxui::Color status_color = ftxui::Color::GrayDark;
        if (!mpris.error.empty()) {
            status = mpris.error;
            status_color = ftxui::Color::RedLight;
        } else if (mpris.opening) {
            status = "Opening in YouTube Music...";
            status_color = ftxui::Color::Cyan;
        } else if (mpris.active) {
            status = mpris.status;
            if (mpris.status == "Playing") {
                status_color = ftxui::Color::Gold1;
            } else if (mpris.status == "Paused") {
                status_color = ftxui::Color::Yellow;
            }
        }

        now_playing =
            ftxui::vbox({
                ftxui::hbox({
                    ftxui::text(title.empty() ? "Nothing playing" : title) |
                        ftxui::bold | ftxui::color(ftxui::Color::Gold1),
                    ftxui::filler(),
                    ftxui::text(status) | ftxui::color(status_color),
                }),
                ftxui::text(artist.empty() ? " " : artist) | ftxui::dim,
                ftxui::gauge(static_cast<float>(
                    progress_of(mpris.position, mpris.duration))) |
                    ftxui::color(ftxui::Color::Gold1),
                ftxui::hbox({
                    ftxui::text(format_time(mpris.position)),
                    ftxui::filler(),
                    ftxui::text(format_time(mpris.duration)),
                }),
            }) |
            ftxui::border;
    } else {
        const PlayerState state = player_.state();
        const std::vector<Track> queue = player_.queue();
        const std::optional<std::size_t> index = player_.current_index();

        ftxui::Elements queue_rows;
        queue_rows.push_back(ftxui::text("Queue") | ftxui::bold);
        queue_rows.push_back(ftxui::separator());
        if (queue.empty()) {
            queue_rows.push_back(ftxui::text("Empty") | ftxui::dim);
        } else {
            std::size_t first = index.value_or(0);
            first = first > 2 ? first - 2 : 0;
            const std::size_t last = std::min(queue.size(), first + 14);
            for (std::size_t i = first; i < last; ++i) {
                const bool current = index && i == *index;
                std::string label = (current ? "> " : "  ") + queue[i].title;
                auto row = ftxui::text(std::move(label));
                if (current) {
                    row = row | ftxui::bold | ftxui::color(ftxui::Color::Gold1);
                }
                queue_rows.push_back(std::move(row));
            }
        }
        right_panel = ftxui::vbox(std::move(queue_rows)) | ftxui::border |
                      ftxui::size(ftxui::WIDTH, ftxui::EQUAL, 36);

        std::string status = "Idle";
        ftxui::Color status_color = ftxui::Color::GrayDark;
        if (!state.error.empty()) {
            status = state.error;
            status_color = ftxui::Color::RedLight;
        } else if (state.loading) {
            status = "Loading...";
            status_color = ftxui::Color::Cyan;
        } else if (state.playing) {
            status = "Playing";
            status_color = ftxui::Color::Gold1;
        } else if (state.paused) {
            status = "Paused";
            status_color = ftxui::Color::Yellow;
        }

        now_playing =
            ftxui::vbox({
                ftxui::hbox({
                    ftxui::text(state.title.empty() ? "Nothing playing"
                                                    : state.title) |
                        ftxui::bold | ftxui::color(ftxui::Color::Gold1),
                    ftxui::filler(),
                    ftxui::text(status) | ftxui::color(status_color),
                }),
                ftxui::text(state.artist.empty() ? " " : state.artist) |
                    ftxui::dim,
                ftxui::gauge(static_cast<float>(
                    progress_of(state.position, state.duration))) |
                    ftxui::color(ftxui::Color::Gold1),
                ftxui::hbox({
                    ftxui::text(format_time(state.position)),
                    ftxui::filler(),
                    ftxui::text(format_time(state.duration)),
                }),
            }) |
            ftxui::border;
    }

    auto footer = ftxui::text(
                      handoff
                          ? "/ search   l liked   p playlists   Space play/pause   "
                            "n/b next/prev   G logout   q quit"
                          : "/ search   l liked   p playlists   Space play/pause   "
                            "n/b next/prev   g Google login   q quit") |
                  ftxui::dim;

    return ftxui::vbox({
        std::move(header),
        ftxui::hbox({std::move(library), std::move(right_panel)}) | ftxui::flex,
        std::move(now_playing),
        std::move(footer),
    });
}

} // namespace sonit::hybrid
