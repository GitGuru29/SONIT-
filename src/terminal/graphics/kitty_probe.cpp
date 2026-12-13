#include "kitty_probe.hpp"
#include <charconv>

namespace sonit::terminal {
std::optional<GraphicsReply> parse_graphics_reply(std::string_view apc) {
    if (!apc.starts_with("Gi=")) return {};
    apc.remove_prefix(3);
    uint32_t id{};
    const auto end = apc.data() + apc.size();
    auto [next, ec] = std::from_chars(apc.data(), end, id);
    if (ec != std::errc{} || !id || next == end) return {};
    if (std::string_view(next, end).starts_with(",p=")) {
        uint32_t placement{};
        auto parsed = std::from_chars(next + 3, end, placement);
        if (parsed.ec != std::errc{}) return {};
        next = parsed.ptr;
    }
    if (next == end || *next != ';' || next + 1 == end) return {};
    std::string_view status(next + 1, end);
    return GraphicsReply{id, status == "OK", status.starts_with("ENOENT")};
}

std::string KittyProbe::begin(uint32_t id, Clock::time_point now) {
    query_id = id;
    deadline = now + std::chrono::milliseconds(300);
    state = GraphicsSupport::Pending;
    return "\033_Ga=q,t=d,f=24,s=1,v=1,i=" + std::to_string(id) + ";AAAA\033\\";
}

int KittyProbe::timeout_ms(Clock::time_point now) {
    if (state != GraphicsSupport::Pending) return -1;
    if (now >= deadline) {
        state = GraphicsSupport::Unavailable;
        return -1;
    }
    return static_cast<int>(std::chrono::ceil<std::chrono::milliseconds>(deadline - now).count());
}

void KittyProbe::receive(GraphicsReply reply, Clock::time_point now) {
    if (timeout_ms(now) < 0 || reply.image_id != query_id) return;
    state = reply.ok ? GraphicsSupport::Available : GraphicsSupport::Unavailable;
}
}
