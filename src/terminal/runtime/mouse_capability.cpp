#include "terminal/input/mouse.hpp"

#include <term.h>
#include <unistd.h>

namespace sonit::terminal {

bool supports_sgr_mouse() {
    int status{};
    if (setupterm(nullptr, STDOUT_FILENO, &status) != 0) return false;
    char* prefix = tigetstr("kmous");
    const bool supported = prefix && prefix != reinterpret_cast<char*>(-1)
        && std::string_view(prefix) == "\033[<";
    del_curterm(cur_term);
    return supported;
}
}
