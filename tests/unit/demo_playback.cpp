#include "application/demo_playback.hpp"
#include "terminal/components/player.hpp"
#include <stdexcept>

using namespace std::chrono_literals;
using namespace sonit;
using namespace sonit::terminal;

int main() {
    DemoPlayback fixture;
    DemoPlayback::Clock::time_point start{};
    fixture.toggle(start);
    auto frame = [&](auto now) {
        auto state = fixture.snapshot(now);
        return compose_player(8, 40, ColorMode::Monochrome,
                              {state.title, state.artist, false, state}).frame;
    };
    auto first = frame(start);
    if (!frame(start + 999ms).diff(&first).empty() ||
        frame(start + 1s).diff(&first) != "\033[6;20H1")
        throw std::runtime_error("one-second tick must update only the elapsed digit");
    fixture.toggle(start + 1250ms);
    if (fixture.timeout_ms(start + 8s) != -1 || fixture.snapshot(start + 8s).elapsed != 1)
        throw std::runtime_error("paused clock advanced");
    fixture.toggle(start + 9s);
    if (fixture.timeout_ms(start + 9s) != 750)
        throw std::runtime_error("resume lost partial second");
    auto end = fixture.snapshot(start + 400s);
    if (end.playing || end.elapsed != end.duration || fixture.timeout_ms(start + 400s) != -1)
        throw std::runtime_error("fixture failed to stop at end");
    fixture.toggle(start + 401s);
    if (fixture.snapshot(start + 401s).elapsed != 0 || !fixture.snapshot(start + 401s).playing)
        throw std::runtime_error("fixture failed to replay");
}
