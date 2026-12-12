#include "terminal/graphics/kitty_probe.hpp"
#include <stdexcept>

using namespace sonit::terminal;
using namespace std::chrono_literals;
int main() {
    KittyProbe probe;
    KittyProbe::Clock::time_point start{};
    if (probe.begin(17, start) != "\033_Ga=q,t=d,f=24,s=1,v=1,i=17;AAAA\033\\")
        throw std::runtime_error("invalid direct query");
    probe.receive({18, true}, start);
    if (probe.support() != GraphicsSupport::Pending || probe.timeout_ms(start) != 300)
        throw std::runtime_error("unrelated reply changed pending probe");
    probe.receive({17, true}, start + 299ms);
    if (probe.support() != GraphicsSupport::Available || probe.timeout_ms(start) != -1)
        throw std::runtime_error("successful reply lost");
    probe.begin(18, start);
    probe.receive({18, false}, start);
    if (probe.support() != GraphicsSupport::Unavailable) throw std::runtime_error("error reply accepted");
    probe.begin(19, start);
    probe.receive({19, true}, start + 301ms);
    if (probe.support() != GraphicsSupport::Unavailable) throw std::runtime_error("late reply accepted");
}
