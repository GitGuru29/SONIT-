#pragma once

#include <cstddef>
#include <string>
#include <string_view>

namespace sonit::hybrid {

std::string random_hex(std::size_t num_bytes);
std::string random_urlsafe(std::size_t num_bytes);
std::string hex_encode(std::string_view data);
std::string md5_hex(std::string_view data);
std::string sha256_base64url(std::string_view data);

} // namespace sonit::hybrid

