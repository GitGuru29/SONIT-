#include "player.hpp"
#include "sidecar.hpp"

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <exception>
#include <iostream>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace {

struct Options {
    std::string python = "python3";
    std::string backend = "backend.py";
    std::string query;
    std::string audio_output = "null";
    int timeout_seconds = 25;
    int limit = 10;
    double speed = 8.0;
};

[[noreturn]] void usage() {
    std::cerr << "usage: hybrid-player-smoke [backendscript] [--python PATH]\n"
                 "       [--query TEXT] [--ao NAME] [--speed N]\n"
                 "       [--timeout SECONDS] [--limit N]\n";
    std::exit(2);
}

Options parse(int argc, char** argv) {
    Options options;
    for (int i = 1; i < argc; ++i) {
        const std::string_view argument = argv[i];
        if (argument == "--python" && i + 1 < argc) {
            options.python = argv[++i];
        } else if (argument == "--query" && i + 1 < argc) {
            options.query = argv[++i];
        } else if (argument == "--ao" && i + 1 < argc) {
            options.audio_output = argv[++i];
        } else if (argument == "--speed" && i + 1 < argc) {
            options.speed = std::stod(argv[++i]);
        } else if (argument == "--timeout" && i + 1 < argc) {
            options.timeout_seconds = std::stoi(argv[++i]);
        } else if (argument == "--limit" && i + 1 < argc) {
            options.limit = std::stoi(argv[++i]);
        } else if (!argument.starts_with("--")) {
            options.backend = argv[i];
        } else {
            usage();
        }
    }
    return options;
}

} // namespace

int main(int argc, char** argv) {
    const Options options = parse(argc, argv);

    try {
        sonit::hybrid::Sidecar sidecar({options.python, options.backend});
        sidecar.start();

        nlohmann::json search = {
            {"cmd", "search"}, {"query", options.query}, {"limit", options.limit}};
        const auto results = sidecar.request(search);

        if (!results.is_array() || results.empty()) {
            std::cerr << "player-smoke: no tracks in library\n";
            return 2;
        }

        std::vector<sonit::hybrid::Track> tracks;
        for (const auto& item : results) {
            tracks.push_back({item.value("id", std::string{}),
                              item.value("title", std::string{}),
                              item.value("artist", std::string{})});
        }

        std::atomic<int> started{0};
        std::atomic<int> prefetched{0};
        std::atomic<bool> finished{false};
        std::atomic<bool> failed{false};
        std::mutex output_mutex;

        sonit::hybrid::PlayerOptions player_options;
        player_options.audio_output = options.audio_output;
        player_options.speed = options.speed;

        sonit::hybrid::Player player(&sidecar, player_options);

        player.set_on_track_started([&](const sonit::hybrid::Track& track) {
            const int count = ++started;
            std::lock_guard lock(output_mutex);
            std::cout << "[start] " << count << ' ' << track.title;
            if (!track.artist.empty()) std::cout << " - " << track.artist;
            std::cout << '\n' << std::flush;
        });
        player.set_on_finished([&] {
            std::lock_guard lock(output_mutex);
            std::cout << "[finished] queue exhausted\n" << std::flush;
            finished.store(true);
        });
        player.set_on_error([&](const std::string& message) {
            std::lock_guard lock(output_mutex);
            std::cerr << "[error] " << message << '\n' << std::flush;
            failed.store(true);
        });
        player.set_on_prefetched([&](const sonit::hybrid::Track& track) {
            const int count = ++prefetched;
            std::lock_guard lock(output_mutex);
            std::cout << "[prefetch] " << count << ' ' << track.title << '\n'
                      << std::flush;
        });

        player.start();
        player.set_queue(tracks);

        const auto deadline = std::chrono::steady_clock::now() +
                              std::chrono::seconds(options.timeout_seconds);
        while (!finished.load() && !failed.load() &&
               std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }

        player.stop();

        const auto state = player.state();
        {
            std::lock_guard lock(output_mutex);
            std::cout << "[state] started=" << started.load()
                      << " prefetched=" << prefetched.load()
                      << " finished=" << finished.load()
                      << " idle=" << state.idle
                      << " position=" << state.position
                      << " duration=" << state.duration << '\n';
        }

        if (failed.load()) return 1;
        if (!finished.load()) {
            std::cerr << "player-smoke: timed out after "
                      << options.timeout_seconds << "s\n";
            return 1;
        }
        if (started.load() < static_cast<int>(tracks.size())) {
            std::cerr << "player-smoke: only " << started.load() << " of "
                      << tracks.size() << " tracks started\n";
            return 1;
        }
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "player-smoke: " << error.what() << '\n';
        return 1;
    }
}
