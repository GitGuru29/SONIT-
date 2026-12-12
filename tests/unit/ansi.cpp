#include "terminal/renderer/ansi.hpp"
#include <stdexcept>

using namespace sonit::terminal;

void expect(const std::string& actual, std::string_view expected) {
    if (actual != expected) throw std::runtime_error("unexpected ANSI frame bytes");
}

int main() {
    Frame initial(3, 12);
    initial.write(0, 0, "SONIT", Style::Bold);
    initial.write(1, 0, "1:09");
    initial.write(2, 2, "界");
    expect(initial.diff(nullptr), "\033[0m\033[2J\033[1;1H\033[1mSONIT\033[0m\033[2;1H1:09\033[3;3H界");
    auto next = initial;
    expect(next.diff(&initial), "");
    next.write(1, 2, "10");
    expect(next.diff(&initial), "\033[2;3H10");
    auto shifted = next;
    shifted.write(2, 3, "字");
    expect(shifted.diff(&next), "\033[3;3H 字");
    auto restyled = shifted;
    restyled.write(2, 3, "字", Style::Bold);
    expect(restyled.diff(&shifted), "\033[3;4H\033[1m字\033[0m");
    Frame empty(3, 12);
    expect(empty.diff(&initial), "\033[1;1H     \033[2;1H    \033[3;3H  ");
    expect(Frame(2, 2).diff(&initial), "\033[0m\033[2J");
}
