#pragma once

#include "common.hpp"

#include <string>

namespace sonit::hybrid {

std::string validate_handoff_url(const std::string& url);
std::string open_official_player(const std::string& url);

class MprisController {
public:
    MprisController();

    MprisStatus status() const;
    std::string control(const std::string& action) const;

private:
    std::string select_player() const;
    bool has_playerctl() const;

    std::string preferred_player_;
};

} // namespace sonit::hybrid

