#include "providers/common.hpp"
#include "providers/google_auth.hpp"
#include "providers/mpris.hpp"
#include "providers/provider_service.hpp"
#include "providers/youtube_music_provider.hpp"

#include <nlohmann/json.hpp>

#include <cstdlib>
#include <exception>
#include <iostream>
#include <string>
#include <string_view>

namespace {

using namespace sonit::hybrid;

nlohmann::json track_to_json(const Track& t) {
    return {{"id", t.id},
            {"title", t.title},
            {"artist", t.artist},
            {"album", t.album},
            {"duration", t.duration},
            {"url", t.url}};
}

nlohmann::json ping_to_json(const PingResult& p) {
    return {{"pong", p.pong},
            {"provider", p.provider},
            {"playback_mode", p.playback_mode},
            {"detail", p.detail},
            {"account", p.account},
            {"channel", p.channel},
            {"version", p.version},
            {"tracks", p.tracks}};
}

nlohmann::json playlist_to_json(const Playlist& pl) {
    return {{"id", pl.id}, {"name", pl.name}, {"track_count", pl.track_count}};
}

int run_self_test() {
    auto expect = [](bool cond, const char* msg) {
        if (!cond) throw std::runtime_error(std::string("self-test failed: ") + msg);
    };

    const std::string scrubbed = redact_url(
        "GET https://host/rest/stream.view?id=1&t=secret&s=salt&api_key=abc");
    expect(scrubbed.find("secret") == std::string::npos, "redact t=");
    expect(scrubbed.find("salt") == std::string::npos, "redact s=");
    expect(scrubbed.find("abc") == std::string::npos, "redact api_key=");
    expect(scrubbed.find("REDACTED") != std::string::npos, "has REDACTED");

    expect(validate_remote_id("trk-1") == "trk-1", "valid id");
    for (const char* bad : {"", " ", "../etc/passwd", "a/b", "a?b=1", "a#b"}) {
        bool threw = false;
        try {
            (void)validate_remote_id(bad);
        } catch (const std::invalid_argument&) {
            threw = true;
        }
        expect(threw, "reject bad remote id");
    }

    expect(parse_iso8601_duration("PT3M42S") == 222, "PT3M42S");
    expect(parse_iso8601_duration("PT1H2M5S") == 3725, "PT1H2M5S");
    expect(parse_iso8601_duration("PT45S") == 45, "PT45S");
    expect(parse_iso8601_duration("invalid") == 0, "invalid duration");

    expect(clean_youtube_artist("Wave Runner - Topic") == "Wave Runner",
           "strip - Topic");
    expect(clean_youtube_artist("Regular Artist") == "Regular Artist",
           "keep regular artist");

    expect(validate_handoff_url("https://music.youtube.com/watch?v=dQw4w9WgXcQ") ==
               "https://music.youtube.com/watch?v=dQw4w9WgXcQ",
           "allow official YT Music URL");
    for (const char* bad : {"http://music.youtube.com/watch?v=x",
                            "https://evil.example/watch?v=x",
                            "file:///etc/passwd"}) {
        bool threw = false;
        try {
            (void)validate_handoff_url(bad);
        } catch (const std::invalid_argument&) {
            threw = true;
        }
        expect(threw, "reject non-official URL");
    }

    std::cout << "[ok] native C++ provider self-tests\n";
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    std::string mode = "smoke";
    std::string query;
    std::string id_arg;
    std::string action_arg;
    int limit = 10;

    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (arg == "--query" && i + 1 < argc) {
            query = argv[++i];
        } else if (arg == "--limit" && i + 1 < argc) {
            limit = std::stoi(argv[++i]);
        } else if (arg == "--self-test") {
            mode = "self-test";
        } else if (arg == "--ping") {
            mode = "ping";
        } else if (arg == "--search" && i + 1 < argc) {
            mode = "search";
            query = argv[++i];
        } else if (arg == "--liked") {
            mode = "liked";
        } else if (arg == "--playlists") {
            mode = "playlists";
        } else if (arg == "--playlist-tracks" && i + 1 < argc) {
            mode = "playlist-tracks";
            id_arg = argv[++i];
        } else if (arg == "--resolve" && i + 1 < argc) {
            mode = "resolve";
            id_arg = argv[++i];
        } else if (arg == "--handoff" && i + 1 < argc) {
            mode = "handoff";
            id_arg = argv[++i];
        } else if (arg == "--mpris-status") {
            mode = "mpris-status";
        } else if (arg == "--mpris-control" && i + 1 < argc) {
            mode = "mpris-control";
            action_arg = argv[++i];
        } else if (arg == "--google-login") {
            mode = "google-login";
        } else if (arg == "--google-logout") {
            mode = "google-logout";
        } else if (arg == "--client-config") {
            mode = "client-config";
        } else {
            std::cerr
                << "usage: hybrid-smoke [--query TEXT] [--limit N] [--self-test]\n"
                << "       [--ping] [--search TEXT] [--liked] [--playlists]\n"
                << "       [--playlist-tracks ID] [--resolve ID] [--handoff ID]\n"
                << "       [--mpris-status] [--mpris-control ACTION]\n"
                << "       [--google-login] [--google-logout] [--client-config]\n";
            return 2;
        }
    }

    try {
        if (mode == "self-test") return run_self_test();

        if (mode == "client-config") {
            const auto [cid, csec] = load_google_client_config();
            const nlohmann::json out = {{"client_id", cid},
                                        {"client_secret", csec}};
            std::cout << out.dump(2) << '\n';
            return 0;
        }

        ProviderService service;

        if (mode == "ping") {
            std::cout << ping_to_json(service.ping()).dump(2) << '\n';
            return 0;
        }
        if (mode == "search") {
            nlohmann::json arr = nlohmann::json::array();
            for (const auto& t : service.search(query, limit))
                arr.push_back(track_to_json(t));
            std::cout << arr.dump(2) << '\n';
            return 0;
        }
        if (mode == "liked") {
            nlohmann::json arr = nlohmann::json::array();
            for (const auto& t : service.liked_songs(limit))
                arr.push_back(track_to_json(t));
            std::cout << arr.dump(2) << '\n';
            return 0;
        }
        if (mode == "playlists") {
            nlohmann::json arr = nlohmann::json::array();
            for (const auto& pl : service.playlists())
                arr.push_back(playlist_to_json(pl));
            std::cout << arr.dump(2) << '\n';
            return 0;
        }
        if (mode == "playlist-tracks") {
            nlohmann::json arr = nlohmann::json::array();
            for (const auto& t : service.playlist_tracks(id_arg, limit))
                arr.push_back(track_to_json(t));
            std::cout << arr.dump(2) << '\n';
            return 0;
        }
        if (mode == "resolve") {
            const auto res = service.resolve(id_arg);
            std::cout << nlohmann::json({{"url", res.url},
                                         {"title", res.title},
                                         {"mode", res.mode}})
                             .dump(2)
                      << '\n';
            return 0;
        }
        if (mode == "handoff") {
            const auto res = service.handoff(id_arg);
            std::cout << nlohmann::json({{"opened", true},
                                         {"url", res.url},
                                         {"title", res.title}})
                             .dump(2)
                      << '\n';
            return 0;
        }
        if (mode == "mpris-status") {
            const auto st = service.mpris_status();
            std::cout << nlohmann::json({{"available", st.available},
                                         {"active", st.active},
                                         {"player", st.player},
                                         {"status", st.status},
                                         {"title", st.title},
                                         {"artist", st.artist},
                                         {"position", st.position},
                                         {"duration", st.duration}})
                             .dump(2)
                      << '\n';
            return 0;
        }
        if (mode == "mpris-control") {
            const std::string player = service.mpris_control(action_arg);
            std::cout << nlohmann::json({{"ok", true},
                                         {"player", player},
                                         {"action", action_arg}})
                             .dump(2)
                      << '\n';
            return 0;
        }
        if (mode == "google-login") {
            const auto res = service.google_login(true, 15);
            std::cout << nlohmann::json({{"authenticated", res.authenticated},
                                         {"email", res.email},
                                         {"name", res.name},
                                         {"token_path", res.token_path}})
                             .dump(2)
                      << '\n';
            return 0;
        }
        if (mode == "google-logout") {
            const bool removed = service.google_logout();
            std::cout << nlohmann::json({{"removed", removed}}).dump(2) << '\n';
            return 0;
        }

        // Default smoke mode: ping + search + resolve first track.
        const auto ping = service.ping();
        std::cout << "[ping]\n" << ping_to_json(ping).dump(2) << "\n\n";

        const auto tracks = service.search(query, limit);
        nlohmann::json arr = nlohmann::json::array();
        for (const auto& t : tracks) arr.push_back(track_to_json(t));
        std::cout << "[search]\n" << arr.dump(2) << "\n\n";

        if (!tracks.empty()) {
            const auto res = service.resolve(tracks.front().id);
            std::cout << "[resolve]\n"
                      << nlohmann::json({{"url", res.url},
                                         {"title", res.title},
                                         {"mode", res.mode}})
                             .dump(2)
                      << '\n';
        } else {
            std::cout << "[resolve] skipped: library has no matches\n";
        }
    } catch (const std::exception& error) {
        std::cerr << "hybrid-smoke: " << error.what() << '\n';
        return 1;
    }

    return 0;
}
