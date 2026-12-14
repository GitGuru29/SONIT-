#include "common.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>

namespace sonit::hybrid {
namespace {

bool is_sensitive_key(std::string_view key) {
    const std::string lowered = to_lower(key);
    return lowered == "t" || lowered == "s" || lowered == "p" ||
           lowered == "api_key" || lowered == "token" ||
           lowered == "password" || lowered == "access_token" ||
           lowered == "refresh_token" || lowered == "client_secret";
}

std::string scrub_single_url(std::string_view raw) {
    const std::size_t qpos = raw.find('?');
    if (qpos == std::string_view::npos) return std::string(raw);

    const std::size_t fpos = raw.find('#', qpos);
    const std::string_view base = raw.substr(0, qpos);
    const std::string_view query =
        fpos == std::string_view::npos ? raw.substr(qpos + 1)
                                       : raw.substr(qpos + 1, fpos - qpos - 1);
    const std::string_view frag =
        fpos == std::string_view::npos ? std::string_view{} : raw.substr(fpos);

    std::string out(base);
    out.push_back('?');
    std::size_t pos = 0;
    bool first = true;
    while (pos <= query.size()) {
        const std::size_t amp = query.find('&', pos);
        const std::string_view pair =
            amp == std::string_view::npos ? query.substr(pos)
                                          : query.substr(pos, amp - pos);
        if (!first) out.push_back('&');
        first = false;

        const std::size_t eq = pair.find('=');
        if (eq == std::string_view::npos) {
            out.append(pair);
        } else {
            const std::string_view k = pair.substr(0, eq);
            out.append(k);
            out.push_back('=');
            if (is_sensitive_key(k)) {
                out.append("REDACTED");
            } else {
                out.append(pair.substr(eq + 1));
            }
        }

        if (amp == std::string_view::npos) break;
        pos = amp + 1;
    }
    out.append(frag);
    return out;
}

} // namespace

std::string env_var(const char* name) {
    const char* value = std::getenv(name);
    return value ? trim(value) : std::string{};
}

std::optional<std::string> env_var_opt(const char* name) {
    const char* value = std::getenv(name);
    if (!value) return std::nullopt;
    return std::string(value);
}

std::string first_env(std::initializer_list<const char*> names) {
    for (const char* name : names) {
        const std::string value = env_var(name);
        if (!value.empty()) return value;
    }
    return {};
}

std::string trim(std::string_view input) {
    std::size_t start = 0;
    while (start < input.size() &&
           std::isspace(static_cast<unsigned char>(input[start]))) {
        ++start;
    }
    std::size_t end = input.size();
    while (end > start &&
           std::isspace(static_cast<unsigned char>(input[end - 1]))) {
        --end;
    }
    return std::string(input.substr(start, end - start));
}

std::string to_lower(std::string_view input) {
    std::string out;
    out.reserve(input.size());
    for (unsigned char ch : input) {
        out.push_back(static_cast<char>(std::tolower(ch)));
    }
    return out;
}

std::vector<std::string> split_whitespace(std::string_view input) {
    std::vector<std::string> tokens;
    std::size_t i = 0;
    while (i < input.size()) {
        while (i < input.size() &&
               std::isspace(static_cast<unsigned char>(input[i]))) {
            ++i;
        }
        const std::size_t start = i;
        while (i < input.size() &&
               !std::isspace(static_cast<unsigned char>(input[i]))) {
            ++i;
        }
        if (i > start) tokens.emplace_back(input.substr(start, i - start));
    }
    return tokens;
}

std::vector<std::string> split_command(std::string_view input) {
    std::vector<std::string> parts;
    std::string current;
    bool in_single = false;
    bool in_double = false;
    bool has_token = false;

    for (std::size_t i = 0; i < input.size(); ++i) {
        const char ch = input[i];
        if (in_single) {
            if (ch == '\'') {
                in_single = false;
            } else {
                current.push_back(ch);
            }
        } else if (in_double) {
            if (ch == '"') {
                in_double = false;
            } else if (ch == '\\' && i + 1 < input.size()) {
                current.push_back(input[++i]);
            } else {
                current.push_back(ch);
            }
        } else if (std::isspace(static_cast<unsigned char>(ch))) {
            if (has_token) {
                parts.push_back(std::move(current));
                current.clear();
                has_token = false;
            }
        } else if (ch == '\'') {
            in_single = true;
            has_token = true;
        } else if (ch == '"') {
            in_double = true;
            has_token = true;
        } else if (ch == '\\' && i + 1 < input.size()) {
            current.push_back(input[++i]);
            has_token = true;
        } else {
            current.push_back(ch);
            has_token = true;
        }
    }
    if (has_token) parts.push_back(std::move(current));
    return parts;
}

std::string url_encode(std::string_view value) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(value.size() + 8);
    for (unsigned char ch : value) {
        if ((ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') ||
            (ch >= '0' && ch <= '9') || ch == '-' || ch == '_' || ch == '.' ||
            ch == '~') {
            out.push_back(static_cast<char>(ch));
        } else {
            out.push_back('%');
            out.push_back(kHex[(ch >> 4) & 0x0F]);
            out.push_back(kHex[ch & 0x0F]);
        }
    }
    return out;
}

std::string build_query(
    const std::vector<std::pair<std::string, std::string>>& params) {
    std::string out;
    for (std::size_t i = 0; i < params.size(); ++i) {
        if (i > 0) out.push_back('&');
        out.append(url_encode(params[i].first));
        out.push_back('=');
        out.append(url_encode(params[i].second));
    }
    return out;
}

std::string redact_url(std::string_view text) {
    std::string result;
    result.reserve(text.size());
    std::size_t pos = 0;
    while (pos < text.size()) {
        const std::size_t http = text.find("http://", pos);
        const std::size_t https = text.find("https://", pos);
        const std::size_t found = std::min(http, https);
        if (found == std::string_view::npos) {
            result.append(text.substr(pos));
            break;
        }
        result.append(text.substr(pos, found - pos));
        std::size_t end = found;
        while (end < text.size() &&
               !std::isspace(static_cast<unsigned char>(text[end])) &&
               text[end] != '\'' && text[end] != '"' && text[end] != '<' &&
               text[end] != '>') {
            ++end;
        }
        result.append(scrub_single_url(text.substr(found, end - found)));
        pos = end;
    }
    return result;
}

std::string validate_remote_id(std::string_view value, std::string_view kind) {
    const std::string cleaned = trim(value);
    if (cleaned.empty()) {
        throw std::invalid_argument(std::string(kind) +
                                    " must be a non-empty string");
    }
    if (cleaned.find("..") != std::string::npos) {
        throw std::invalid_argument("invalid " + std::string(kind) + ": " +
                                    cleaned);
    }
    for (unsigned char ch : cleaned) {
        if (ch < 32 || ch == '/' || ch == '\\' || ch == '?' || ch == '#') {
            throw std::invalid_argument("invalid " + std::string(kind) + ": " +
                                        cleaned);
        }
    }
    return cleaned;
}

std::string normalize_http_base_url(std::string_view raw,
                                    std::string_view label,
                                    std::string_view strip_suffix) {
    std::string cleaned = trim(raw);
    while (!cleaned.empty() && cleaned.back() == '/') cleaned.pop_back();
    if (!strip_suffix.empty() && cleaned.size() > strip_suffix.size() &&
        cleaned.ends_with(strip_suffix)) {
        cleaned.erase(cleaned.size() - strip_suffix.size());
        while (!cleaned.empty() && cleaned.back() == '/') cleaned.pop_back();
    }
    const bool valid_scheme =
        cleaned.starts_with("http://") || cleaned.starts_with("https://");
    const std::size_t host_start =
        cleaned.starts_with("https://") ? 8u : 7u;
    if (!valid_scheme || cleaned.size() <= host_start ||
        cleaned[host_start] == '/') {
        throw std::invalid_argument("invalid " + std::string(label) +
                                    " URL: " + std::string(raw));
    }
    return cleaned;
}

int clamp_limit(int value, int maximum) {
    if (value < 1) return 1;
    if (value > maximum) return maximum;
    return value;
}

long parse_timeout_seconds(long default_seconds) {
    const std::string raw = env_var("SONIT_HTTP_TIMEOUT");
    if (raw.empty()) return default_seconds;
    try {
        const long parsed = std::stol(raw);
        return std::clamp(parsed, 1L, 120L);
    } catch (...) {
        return default_seconds;
    }
}

bool insecure_tls_enabled() {
    const std::string raw = to_lower(env_var("SONIT_INSECURE_TLS"));
    return raw == "1" || raw == "true" || raw == "yes";
}

std::filesystem::path expand_user(std::string_view raw) {
    if (raw.empty()) return {};
    if (raw == "~" || raw.starts_with("~/")) {
        const std::string home = env_var("HOME");
        if (!home.empty()) {
            if (raw.size() == 1) return std::filesystem::path(home);
            return std::filesystem::path(home) / std::string(raw.substr(2));
        }
    }
    return std::filesystem::path(std::string(raw));
}

std::filesystem::path default_config_dir() {
    const std::string xdg = env_var("XDG_CONFIG_HOME");
    if (!xdg.empty()) return expand_user(xdg) / "sonit";
    return expand_user("~") / ".config" / "sonit";
}

} // namespace sonit::hybrid

