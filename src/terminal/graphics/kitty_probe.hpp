#pragma once
#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace sonit::terminal {

struct GraphicsReply {
    uint32_t image_id;
    bool ok;
    bool missing{};
    bool operator==(const GraphicsReply&) const = default;
};

std::optional<GraphicsReply> parse_graphics_reply(std::string_view apc);

enum class GraphicsSupport { Unavailable, Pending, Available };

class KittyProbe {
public:
    using Clock = std::chrono::steady_clock;
    std::string begin(uint32_t id, Clock::time_point now);
    void receive(GraphicsReply reply, Clock::time_point now);
    int timeout_ms(Clock::time_point now);
    GraphicsSupport support() const { return state; }

private:
    GraphicsSupport state = GraphicsSupport::Unavailable;
    Clock::time_point deadline{};
    uint32_t query_id{};
};
}
