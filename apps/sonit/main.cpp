#include "terminal/runtime/session.hpp"

#include <exception>
#include <iostream>

int main() {
    try {
        sonit::terminal::run_session();
    } catch (const std::exception& error) {
        std::cerr << "sonit: " << error.what() << '\n';
        return 1;
    }
}
