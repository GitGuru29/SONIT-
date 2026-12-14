#include "crypto.hpp"

#include <openssl/evp.h>
#include <openssl/rand.h>

#include <array>
#include <cstdint>
#include <stdexcept>
#include <vector>

namespace sonit::hybrid {
namespace {

std::string to_hex(const unsigned char* data, std::size_t len) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(len * 2);
    for (std::size_t i = 0; i < len; ++i) {
        out.push_back(kHex[(data[i] >> 4) & 0x0F]);
        out.push_back(kHex[data[i] & 0x0F]);
    }
    return out;
}

std::string base64url_encode(const unsigned char* data, std::size_t len) {
    static constexpr char kTable[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    std::string out;
    out.reserve(((len + 2) / 3) * 4);
    std::size_t i = 0;
    while (i + 3 <= len) {
        const std::uint32_t triple =
            (static_cast<std::uint32_t>(data[i]) << 16) |
            (static_cast<std::uint32_t>(data[i + 1]) << 8) |
            static_cast<std::uint32_t>(data[i + 2]);
        out.push_back(kTable[(triple >> 18) & 0x3F]);
        out.push_back(kTable[(triple >> 12) & 0x3F]);
        out.push_back(kTable[(triple >> 6) & 0x3F]);
        out.push_back(kTable[triple & 0x3F]);
        i += 3;
    }
    const std::size_t rem = len - i;
    if (rem == 1) {
        const std::uint32_t val = static_cast<std::uint32_t>(data[i]) << 16;
        out.push_back(kTable[(val >> 18) & 0x3F]);
        out.push_back(kTable[(val >> 12) & 0x3F]);
    } else if (rem == 2) {
        const std::uint32_t val =
            (static_cast<std::uint32_t>(data[i]) << 16) |
            (static_cast<std::uint32_t>(data[i + 1]) << 8);
        out.push_back(kTable[(val >> 18) & 0x3F]);
        out.push_back(kTable[(val >> 12) & 0x3F]);
        out.push_back(kTable[(val >> 6) & 0x3F]);
    }
    return out;
}

std::vector<unsigned char> random_bytes(std::size_t count) {
    std::vector<unsigned char> buf(count);
    if (count > 0 && RAND_bytes(buf.data(), static_cast<int>(count)) != 1) {
        throw std::runtime_error("OpenSSL RAND_bytes failed");
    }
    return buf;
}

std::vector<unsigned char> digest(const EVP_MD* md, std::string_view data) {
    EVP_MD_CTX* ctx = EVP_MD_CTX_new();
    if (!ctx) throw std::runtime_error("EVP_MD_CTX_new failed");
    std::array<unsigned char, EVP_MAX_MD_SIZE> out{};
    unsigned int out_len = 0;
    const bool ok =
        EVP_DigestInit_ex(ctx, md, nullptr) == 1 &&
        EVP_DigestUpdate(ctx, data.data(), data.size()) == 1 &&
        EVP_DigestFinal_ex(ctx, out.data(), &out_len) == 1;
    EVP_MD_CTX_free(ctx);
    if (!ok) throw std::runtime_error("OpenSSL EVP_Digest failed");
    return std::vector<unsigned char>(out.begin(), out.begin() + out_len);
}

} // namespace

std::string random_hex(std::size_t num_bytes) {
    const auto bytes = random_bytes(num_bytes);
    return to_hex(bytes.data(), bytes.size());
}

std::string random_urlsafe(std::size_t num_bytes) {
    const auto bytes = random_bytes(num_bytes);
    return base64url_encode(bytes.data(), bytes.size());
}

std::string hex_encode(std::string_view data) {
    return to_hex(reinterpret_cast<const unsigned char*>(data.data()),
                  data.size());
}

std::string md5_hex(std::string_view data) {
    const auto sum = digest(EVP_md5(), data);
    return to_hex(sum.data(), sum.size());
}

std::string sha256_base64url(std::string_view data) {
    const auto sum = digest(EVP_sha256(), data);
    return base64url_encode(sum.data(), sum.size());
}

} // namespace sonit::hybrid

