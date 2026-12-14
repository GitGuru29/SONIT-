#include "providers/provider_service.hpp"
#include "ui.hpp"

#include <algorithm>
#include <chrono>
#include <exception>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace {

void usage(const char* program) {
    std::cout
        << "usage: " << program
        << " [--ao DRIVER] [--speed FACTOR]\n"
        << "       " << program
        << " --google-login [--client-secrets PATH] [--no-browser]\n"
        << "       " << program << " --google-status | --google-logout\n"
        << "\n"
        << "  --ao DRIVER            libmpv audio output (default: auto, null for tests)\n"
        << "  --speed FACTOR         playback speed multiplier (default: 1.0)\n"
        << "  --google-login         sign in with Google via browser OAuth 2.0 PKCE\n"
        << "  --client-secrets PATH  Google Cloud Desktop OAuth JSON path\n"
        << "  --no-browser           print the Google auth URL instead of opening browser\n"
        << "  --google-status        show current Google sign-in status\n"
        << "  --google-logout        remove stored Google OAuth tokens\n"
        << "\n"
        << "Keys: / search, l liked, p playlists, g/G Google login/logout,\n"
        << "      Space play/pause, n/b next/prev, q quit.\n";
}

} // namespace

int main(int argc, char** argv) {
    sonit::hybrid::Ui::Options options;
    bool do_google_login = false;
    bool do_google_status = false;
    bool do_google_logout = false;
    bool no_browser = false;
    std::filesystem::path client_secrets;

    try {
        for (int i = 1; i < argc; ++i) {
            const std::string_view argument = argv[i];
            if (argument == "--help" || argument == "-h") {
                usage(argv[0]);
                return 0;
            }
            if (argument == "--ao") {
                if (i + 1 >= argc) throw std::runtime_error("--ao needs a value");
                options.player.audio_output = argv[++i];
            } else if (argument == "--speed") {
                if (i + 1 >= argc) throw std::runtime_error("--speed needs a value");
                options.player.speed = std::stod(argv[++i]);
            } else if (argument == "--google-login") {
                do_google_login = true;
            } else if (argument == "--google-status") {
                do_google_status = true;
            } else if (argument == "--google-logout") {
                do_google_logout = true;
            } else if (argument == "--no-browser") {
                no_browser = true;
            } else if (argument == "--client-secrets") {
                if (i + 1 >= argc) {
                    throw std::runtime_error("--client-secrets needs a value");
                }
                client_secrets = sonit::hybrid::expand_user(argv[++i]);
            } else {
                throw std::runtime_error("unknown option: " +
                                         std::string(argument));
            }
        }

        if (do_google_login || do_google_status || do_google_logout) {
            sonit::hybrid::ProviderService service;
            if (do_google_login) {
                const auto res = service.google_login(
                    !no_browser, 180, client_secrets,
                    [](const std::string& url) {
                        std::cout
                            << "Open this URL in your browser to sign in with "
                               "Google:\n\n  "
                            << url << "\n\nWaiting for OAuth callback on "
                            << "127.0.0.1...\n"
                            << std::flush;
                    });
                const std::string who =
                    !res.email.empty()
                        ? res.email
                        : (!res.name.empty() ? res.name : "Google account");
                std::cout << "\nSigned in as " << who << ".\n"
                          << "Tokens saved (0600) to " << res.token_path
                          << '\n';
                return 0;
            }
            if (do_google_status) {
                const auto info = service.google_status();
                if (!info.has_tokens) {
                    std::cout << "Not signed in to Google.\n"
                              << "Expected token file: " << info.token_path
                              << '\n';
                    return 1;
                }
                const double now =
                    std::chrono::duration<double>(
                        std::chrono::system_clock::now().time_since_epoch())
                        .count();
                const long remaining =
                    static_cast<long>(std::max(0.0, info.expires_at - now));
                const std::string who =
                    !info.email.empty()
                        ? info.email
                        : (!info.name.empty() ? info.name : "(unknown)");
                std::cout << "Signed in as: " << who << '\n'
                          << "Token file:   " << info.token_path << '\n'
                          << "Expires in:   " << remaining << "s (refresh_token="
                          << (info.has_refresh_token ? "yes" : "no") << ")\n";
                return 0;
            }
            if (do_google_logout) {
                const bool removed = service.google_logout();
                std::cout << (removed ? "Removed stored Google tokens.\n"
                                      : "Already signed out.\n");
                return 0;
            }
        }

        sonit::hybrid::Ui ui(std::move(options));
        return ui.run();
    } catch (const std::exception& failure) {
        std::cerr << "hybrid-ui: " << failure.what() << '\n';
        return 1;
    }
}
