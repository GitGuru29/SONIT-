#pragma once
#include "kitty_probe.hpp"
#include <optional>

namespace sonit::terminal {

struct ImageArea {
    unsigned column, row, columns, rows;
    bool operator==(const ImageArea&) const = default;
};

// One resident image and one independently movable placement in the demo session.
class KittyCover {
public:
    explicit KittyCover(uint32_t image_id) : id(image_id) {}
    std::string upload(std::string_view digest, std::string_view encoded);
    void receive(GraphicsReply reply);
    bool ready() const { return state == State::Ready; }
    std::string place(std::optional<ImageArea> target);
    std::string release() const;

private:
    enum class State { Empty, Uploading, Ready, Failed };
    uint32_t id;
    State state = State::Empty;
    std::string hash;
    bool retried{};
    std::optional<ImageArea> placed;
};
}
