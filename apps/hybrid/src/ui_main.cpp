#include "ui.hpp"

#include <exception>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace {

void usage(const char* program) {
    std::cout
        << "usage: " << program << " [BACKEND] [--python PATH] [--ao DRIVER]"
        << " [--speed FACTOR]\n"
        << "\n"
        << "  BACKEND        path to backend.py (default: backend.py)\n"
        << "  --python PATH  interpreter used for the sidecar (default: python3)\n"
        << "  --ao DRIVER    libmpv audio output (default: auto, use null for tests)\n"
        << "  --speed FACTOR playback speed multiplier (default: 1.0)\n"
        << "\n"
        << "Keys: / search, Tab focus, Space play/pause, n next, q quit.\n";
}

} // namespace

int main(int argc, char** argv) {
    sonit::hybrid::Ui::Options options;

    try {
        for (int i = 1; i < argc; ++i) {
            const std::string_view argument = argv[i];
            if (argument == "--help" || argument == "-h") {
                usage(argv[0]);
                return 0;
            }
            if (argument == "--python") {
                if (i + 1 >= argc) throw std::runtime_error("--python needs a value");
                options.python = argv[++i];
            } else if (argument == "--ao") {
                if (i + 1 >= argc) throw std::runtime_error("--ao needs a value");
                options.player.audio_output = argv[++i];
            } else if (argument == "--speed") {
                if (i + 1 >= argc) throw std::runtime_error("--speed needs a value");
                options.player.speed = std::stod(argv[++i]);
            } else if (!argument.empty() && argument.front() != '-') {
                options.backend = std::string(argument);
            } else {
                throw std::runtime_error("unknown option: " +
                                         std::string(argument));
            }
        }

        sonit::hybrid::Ui ui(std::move(options));
        return ui.run();
    } catch (const std::exception& failure) {
        std::cerr << "hybrid-ui: " << failure.what() << '\n';
        usage(argv[0]);
        return 1;
    }
}
