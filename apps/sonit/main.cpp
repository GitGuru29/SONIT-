#include "terminal/runtime/session.hpp"

#include <exception>
#include <iostream>
#include <string_view>

int main(int argc, char** argv) {
    bool demo = false, plain = false;
    for (int i = 1; i < argc; ++i) {
        std::string_view option(argv[i]);
        if (option == "--demo") demo = true;
        else if (option == "--plain") plain = true;
        else {
            std::cerr << "Usage: sonit [--demo] [--plain]\n";
            return 2;
        }
    }
    try {
        sonit::terminal::run_session(demo, plain);
    } catch (const std::exception& error) {
        std::cerr << "sonit: " << error.what() << '\n';
        return 1;
    }
}
