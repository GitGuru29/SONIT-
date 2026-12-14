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

double progress_of(const PlayerState& state) {
    if (state.duration <= 0.0 || !std::isfinite(state.duration))
        return 0.0;
    return std::clamp(state.position / state.duration, 0.0, 1.0);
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
        submit_search();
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
    input_option.placeholder = "Search your library";
    input_option.multiline = false;
    input_option.on_enter = [this] { submit_search(); };
    input_ = ftxui::Input(&query_, input_option);

    ftxui::MenuOption menu_option = ftxui::MenuOption::Vertical();
    menu_option.entries = &menu_labels_;
    menu_option.selected = &selected_;
    menu_option.on_enter = [this] { play_selected(); };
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

    search_thread_ =
        std::jthread([this](std::stop_token token) { search_loop(token); });
    tick_thread_ =
        std::jthread([this](std::stop_token token) { tick_loop(token); });
}

void Ui::shutdown() {
    // Stop the ticker before touching the player: it reads player state.
    if (tick_thread_.joinable()) tick_thread_.request_stop();
    if (tick_thread_.joinable()) tick_thread_.join();

    player_.set_on_track_started({});
    player_.set_on_finished({});
    player_.set_on_error({});
    player_.set_on_prefetched({});

    // Stopping the sidecar first fails any in-flight search, load, or prefetch
    // request immediately so joining worker threads cannot hang on the network.
    sidecar_.stop();
    player_.stop();

    {
        std::lock_guard lock(search_mutex_);
        search_stop_ = true;
    }
    search_cv_.notify_all();
    if (search_thread_.joinable()) search_thread_.join();
}

void Ui::search_loop(std::stop_token token) {
    while (!token.stop_requested()) {
        std::string query;
        {
            std::unique_lock lock(search_mutex_);
            search_cv_.wait(lock, [this, &token] {
                return search_stop_ || search_request_.has_value() ||
                       token.stop_requested();
            });
            if (search_stop_ || token.stop_requested()) return;
            query = std::move(*search_request_);
            search_request_.reset();
        }

        std::vector<Track> tracks;
        std::string error;
        try {
            const nlohmann::json reply = sidecar_.request(
                {{"cmd", "search"}, {"query", query}, {"limit", 200}});
            if (reply.is_array()) {
                for (const auto& item : reply) {
                    tracks.push_back(
                        {item.value("id", std::string{}),
                         item.value("title", std::string{}),
                         item.value("artist", std::string{})});
                }
            } else {
                error = "unexpected search reply";
            }
        } catch (const std::exception& failure) {
            error = failure.what();
        }
        on_results(std::move(tracks), std::move(error));
    }
}

void Ui::tick_loop(std::stop_token token) {
    using namespace std::chrono_literals;
    while (!token.stop_requested()) {
        for (int i = 0; i < 5 && !token.stop_requested(); ++i)
            std::this_thread::sleep_for(50ms);
        if (token.stop_requested()) break;
        const PlayerState current = player_.state();
        if (current.playing || current.loading) notify();
    }
}

void Ui::on_results(std::vector<Track> tracks, std::string error) {
    {
        std::lock_guard lock(results_mutex_);
        pending_tracks_ = std::move(tracks);
        pending_error_ = std::move(error);
        ++pending_version_;
    }
    notify();
}

void Ui::report_error(const std::string& message) {
    {
        std::lock_guard lock(results_mutex_);
        pending_error_ = message;
        ++pending_version_;
    }
    notify();
}

void Ui::notify() {
    if (screen_) screen_->PostEvent(ftxui::Event::Custom);
}

void Ui::sync_results() {
    std::vector<Track> tracks;
    std::string error;
    std::uint64_t version = 0;
    {
        std::lock_guard lock(results_mutex_);
        if (pending_version_ == seen_version_) return;
        version = pending_version_;
        tracks = pending_tracks_;
        error = pending_error_;
        seen_version_ = version;
    }

    menu_tracks_ = std::move(tracks);
    menu_labels_.clear();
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

void Ui::submit_search() {
    {
        std::lock_guard lock(search_mutex_);
        search_request_ = query_;
    }
    status_ = "Searching...";
    search_cv_.notify_one();
    notify();
}

void Ui::play_selected() {
    if (selected_ < 0) return;
    const auto start = static_cast<std::size_t>(selected_);
    if (start >= menu_tracks_.size()) return;
    player_.set_queue(menu_tracks_, start);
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
        player_.toggle();
        return true;
    }
    if (event == ftxui::Event::Character('n')) {
        player_.next();
        notify();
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

    const PlayerState state = player_.state();
    const std::vector<Track> queue = player_.queue();
    const std::optional<std::size_t> index = player_.current_index();

    auto header = ftxui::hbox({
                      ftxui::text("SONIT") | ftxui::bold |
                          ftxui::color(ftxui::Color::Gold1),
                      ftxui::text("  "),
                      input_->Render() | ftxui::flex,
                  }) |
                  ftxui::border;

    ftxui::Elements library_rows;
    library_rows.push_back(ftxui::hbox({
        ftxui::text("Library") | ftxui::bold,
        ftxui::filler(),
        ftxui::text(status_) | ftxui::dim,
    }));
    library_rows.push_back(ftxui::separator());
    library_rows.push_back(menu_->Render() | ftxui::vscroll_indicator |
                           ftxui::frame | ftxui::flex);
    if (menu_labels_.empty()) {
        library_rows.push_back(ftxui::text("No tracks. Press / and search.") |
                               ftxui::dim);
    }
    auto library = ftxui::vbox(std::move(library_rows)) | ftxui::border |
                   ftxui::flex;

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
    auto queue_panel = ftxui::vbox(std::move(queue_rows)) | ftxui::border |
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

    auto now_playing =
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
            ftxui::gauge(static_cast<float>(progress_of(state))) |
                ftxui::color(ftxui::Color::Gold1),
            ftxui::hbox({
                ftxui::text(format_time(state.position)),
                ftxui::filler(),
                ftxui::text(format_time(state.duration)),
            }),
        }) |
        ftxui::border;

    auto footer =
        ftxui::text(
            "/ search   Tab focus   Space play/pause   n next   q quit   "
            "Ctrl+C exit") |
        ftxui::dim;

    return ftxui::vbox({
        std::move(header),
        ftxui::hbox({std::move(library), std::move(queue_panel)}) |
            ftxui::flex,
        std::move(now_playing),
        std::move(footer),
    });
}

} // namespace sonit::hybrid
