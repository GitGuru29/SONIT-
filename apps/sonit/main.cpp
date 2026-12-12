#include "terminal/runtime/session.hpp"

#include <exception>
#include <iostream>
#include <string_view>

int main(int argc, char** argv) {
    bool demo = argc == 2 && std::string_view(argv[1]) == "--demo";
    if (argc > 1 && !demo) {
        std::cerr << "Usage: sonit [--demo]\n";
        return 2;
    }
    try {
        sonit::terminal::run_session(demo);
    } catch (const std::exception& error) {
        std::cerr << "sonit: " << error.what() << '\n';
        return 1;
    }
}
