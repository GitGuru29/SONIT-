#include "sidecar.hpp"

#include <exception>
#include <iostream>
#include <string>
#include <string_view>

namespace {

struct Options {
    std::string python = "python3";
    std::string backend = "backend.py";
    std::string query;
};

Options parse(int argc, char** argv) {
    Options options;
    for (int i = 1; i < argc; ++i) {
        const std::string_view argument = argv[i];
        if (argument == "--python" && i + 1 < argc) {
            options.python = argv[++i];
        } else if (argument == "--query" && i + 1 < argc) {
            options.query = argv[++i];
        } else if (!argument.starts_with("--")) {
            options.backend = argument;
        } else {
            std::cerr << "usage: hybrid-smoke [backendscript] "
                         "[--python PATH] [--query TEXT]\n";
            std::exit(2);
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

        nlohmann::json ping_request = {{"cmd", "ping"}};
        const auto ping = sidecar.request(ping_request);
        std::cout << "[ping]\n" << ping.dump(2) << "\n\n";

        nlohmann::json search_request = {
            {"cmd", "search"}, {"query", options.query}, {"limit", 10}};
        const auto results = sidecar.request(search_request);
        std::cout << "[search]\n" << results.dump(2) << "\n\n";

        if (results.is_array() && !results.empty()) {
            nlohmann::json resolve_request = {{"cmd", "resolve"}};
            resolve_request["id"] = results.front().at("id");
            const auto resolved = sidecar.request(resolve_request);
            std::cout << "[resolve]\n" << resolved.dump(2) << "\n";
        } else {
            std::cout << "[resolve] skipped: library has no matches\n";
        }
    } catch (const std::exception& error) {
        std::cerr << "hybrid-smoke: " << error.what() << "\n";
        return 1;
    }

    return 0;
}
