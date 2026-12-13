#include "kitty_cover.hpp"

namespace sonit::terminal {

std::string KittyCover::upload(std::string_view digest, std::string_view encoded) {
    if (digest == hash && state != State::Empty) return {};
    if (digest != hash) retried = false;
    auto output = release();
    if (!hash.empty()) ++id;
    hash = digest;
    placed.reset();
    state = State::Uploading;
    std::string header = "a=t,t=d,f=100,i=" + std::to_string(id) + ",";
    while (!encoded.empty()) {
        auto chunk = encoded.substr(0, 4096);
        encoded.remove_prefix(chunk.size());
        output += "\033_G" + header + (encoded.empty() ? "m=0;" : "m=1;");
        output += chunk;
        output += "\033\\";
        header.clear();
    }
    return output;
}

void KittyCover::receive(GraphicsReply reply) {
    if (reply.image_id != id) return;
    if (reply.missing && state == State::Ready && !retried) {
        retried = true;
        state = State::Empty;
        placed.reset();
    } else if (!reply.ok) state = State::Failed;
    else if (state == State::Uploading) state = State::Ready;
}

std::string KittyCover::place(std::optional<ImageArea> target) {
    if (!ready()) target.reset();
    if (placed == target) return {};
    auto image = std::to_string(id);
    std::string output;
    if (placed) output = "\033_Ga=d,d=i,i=" + image + ",p=1,q=2;\033\\";
    if (target) {
        output += "\033[" + std::to_string(target->row + 1) + ";" + std::to_string(target->column + 1) + "H";
        output += "\033_Ga=p,i=" + image + ",p=1,C=1,c=" + std::to_string(target->columns)
            + ",r=" + std::to_string(target->rows) + ";\033\\";
    }
    placed = target;
    return output;
}

std::string KittyCover::release() const {
    if (state == State::Empty) return {};
    return "\033_Ga=d,d=I,i=" + std::to_string(id) + ",q=2;\033\\";
}
}
