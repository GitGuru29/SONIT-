#include "google_auth.hpp"

#include "crypto.hpp"
#include "http_client.hpp"

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <chrono>
#include <cstring>
#include <ctime>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <unordered_map>

namespace sonit::hybrid {
namespace {

constexpr const char* kDefaultAuthUrl =
    "https://accounts.google.com/o/oauth2/v2/auth";
constexpr const char* kDefaultTokenUrl = "https://oauth2.googleapis.com/token";
constexpr const char* kDefaultUserinfoUrl =
    "https://www.googleapis.com/oauth2/v2/userinfo";
constexpr const char* kYouTubeScopes =
    "https://www.googleapis.com/auth/youtube.readonly "
    "https://www.googleapis.com/auth/userinfo.email "
    "https://www.googleapis.com/auth/userinfo.profile";

double now_unix() {
    using namespace std::chrono;
    return duration<double>(system_clock::now().time_since_epoch()).count();
}

void write_secure_json(const std::filesystem::path& path,
                       const nlohmann::json& payload) {
    std::error_code ec;
    if (path.has_parent_path()) {
        std::filesystem::create_directories(path.parent_path(), ec);
        ::chmod(path.parent_path().c_str(), 0700);
    }

    const std::filesystem::path tmp =
        path.string() + ".tmp." + std::to_string(::getpid());
    const int fd =
        ::open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (fd < 0) {
        throw std::runtime_error("failed to create token file: " +
                                 std::string(std::strerror(errno)));
    }

    const std::string data = payload.dump(2) + "\n";
    std::size_t offset = 0;
    while (offset < data.size()) {
        const ssize_t n = ::write(fd, data.data() + offset, data.size() - offset);
        if (n < 0) {
            if (errno == EINTR) continue;
            const int err = errno;
            ::close(fd);
            ::unlink(tmp.c_str());
            throw std::runtime_error("failed to write token file: " +
                                     std::string(std::strerror(err)));
        }
        offset += static_cast<std::size_t>(n);
    }
    ::fchmod(fd, 0600);
    ::close(fd);

    if (::rename(tmp.c_str(), path.c_str()) != 0) {
        const int err = errno;
        ::unlink(tmp.c_str());
        throw std::runtime_error("failed to persist token file: " +
                                 std::string(std::strerror(err)));
    }
    ::chmod(path.c_str(), 0600);
}

std::string url_decode(std::string_view input) {
    std::string out;
    out.reserve(input.size());
    auto hex_val = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    for (std::size_t i = 0; i < input.size(); ++i) {
        if (input[i] == '+') {
            out.push_back(' ');
        } else if (input[i] == '%' && i + 2 < input.size()) {
            const int hi = hex_val(input[i + 1]);
            const int lo = hex_val(input[i + 2]);
            if (hi >= 0 && lo >= 0) {
                out.push_back(static_cast<char>((hi << 4) | lo));
                i += 2;
            } else {
                out.push_back(input[i]);
            }
        } else {
            out.push_back(input[i]);
        }
    }
    return out;
}

std::unordered_map<std::string, std::string> parse_query_string(
    std::string_view query) {
    std::unordered_map<std::string, std::string> out;
    std::size_t pos = 0;
    while (pos <= query.size()) {
        const std::size_t amp = query.find('&', pos);
        const std::string_view pair =
            amp == std::string_view::npos ? query.substr(pos)
                                          : query.substr(pos, amp - pos);
        if (!pair.empty()) {
            const std::size_t eq = pair.find('=');
            if (eq == std::string_view::npos) {
                out[url_decode(pair)] = "";
            } else {
                out[url_decode(pair.substr(0, eq))] =
                    url_decode(pair.substr(eq + 1));
            }
        }
        if (amp == std::string_view::npos) break;
        pos = amp + 1;
    }
    return out;
}

std::string html_escape(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (char ch : text) {
        switch (ch) {
        case '&': out += "&amp;"; break;
        case '<': out += "&lt;"; break;
        case '>': out += "&gt;"; break;
        case '"': out += "&quot;"; break;
        default: out.push_back(ch); break;
        }
    }
    return out;
}

void spawn_detached(const std::vector<std::string>& args) {
    if (args.empty()) return;
    const pid_t pid = ::fork();
    if (pid < 0) {
        throw std::runtime_error("fork failed while launching browser");
    }
    if (pid == 0) {
        ::setsid();
        const int devnull = ::open("/dev/null", O_RDWR);
        if (devnull >= 0) {
            ::dup2(devnull, STDIN_FILENO);
            ::dup2(devnull, STDOUT_FILENO);
            ::dup2(devnull, STDERR_FILENO);
            if (devnull > STDERR_FILENO) ::close(devnull);
        }
        std::vector<char*> argv;
        argv.reserve(args.size() + 1);
        for (const auto& part : args) {
            argv.push_back(const_cast<char*>(part.c_str()));
        }
        argv.push_back(nullptr);
        ::execvp(argv[0], argv.data());
        ::_exit(127);
    }
}

void launch_oauth_browser(const std::string& authorize_url) {
    const std::string custom =
        first_env({"SONIT_OAUTH_OPEN_CMD", "SONIT_OPEN_CMD"});
    std::vector<std::string> cmd;
    if (!custom.empty()) {
        cmd = split_command(custom);
    } else {
        cmd = {"xdg-open"};
    }
    cmd.push_back(authorize_url);
    spawn_detached(cmd);
}

void send_http_reply(int client_fd, int status, const char* status_text,
                     const std::string& body) {
    const std::string response =
        "HTTP/1.1 " + std::to_string(status) + " " + status_text +
        "\r\nContent-Type: text/html; charset=utf-8\r\n"
        "Content-Length: " +
        std::to_string(body.size()) +
        "\r\nConnection: close\r\n\r\n" + body;
    std::size_t off = 0;
    while (off < response.size()) {
        const ssize_t n =
            ::send(client_fd, response.data() + off, response.size() - off,
                   MSG_NOSIGNAL);
        if (n <= 0) break;
        off += static_cast<std::size_t>(n);
    }
}

} // namespace

std::filesystem::path default_google_token_path() {
    const std::string configured = env_var("SONIT_GOOGLE_TOKENS");
    if (!configured.empty()) return expand_user(configured);
    return default_config_dir() / "google_tokens.json";
}

std::filesystem::path default_google_client_secrets_path() {
    const std::string configured = env_var("SONIT_GOOGLE_CLIENT_SECRETS");
    if (!configured.empty()) return expand_user(configured);
    return default_config_dir() / "google_client_secret.json";
}

std::vector<std::filesystem::path> system_google_client_secrets_paths() {
    const std::string raw = env_var("SONIT_SYSTEM_CONFIG_DIRS");
    std::vector<std::filesystem::path> paths;
    if (!raw.empty()) {
        std::size_t pos = 0;
        while (pos <= raw.size()) {
            const std::size_t colon = raw.find(':', pos);
            const std::string part =
                trim(colon == std::string::npos
                         ? std::string_view(raw).substr(pos)
                         : std::string_view(raw).substr(pos, colon - pos));
            if (!part.empty()) {
                paths.push_back(std::filesystem::path(part) /
                                "google_client_secret.json");
            }
            if (colon == std::string::npos) break;
            pos = colon + 1;
        }
    } else {
        paths.emplace_back("/etc/sonit/google_client_secret.json");
        paths.emplace_back("/usr/share/sonit/google_client_secret.json");
    }
    return paths;
}

std::pair<std::string, std::string> load_google_client_config(
    const std::filesystem::path& explicit_secrets_path) {
    const std::string env_id = env_var("SONIT_GOOGLE_CLIENT_ID");
    const std::string env_secret = env_var("SONIT_GOOGLE_CLIENT_SECRET");
    if (!env_id.empty()) return {env_id, env_secret};

    std::vector<std::filesystem::path> candidates;
    if (!explicit_secrets_path.empty()) {
        candidates.push_back(explicit_secrets_path);
    } else {
        candidates.push_back(default_google_client_secrets_path());
        auto sys_paths = system_google_client_secrets_paths();
        candidates.insert(candidates.end(), sys_paths.begin(), sys_paths.end());
    }

    for (const auto& candidate : candidates) {
        std::error_code ec;
        if (!std::filesystem::is_regular_file(candidate, ec)) continue;

        std::ifstream input(candidate);
        if (!input) {
            throw std::runtime_error("failed to open Google client secrets: " +
                                     candidate.string());
        }
        nlohmann::json raw;
        try {
            input >> raw;
        } catch (const nlohmann::json::exception& err) {
            throw std::runtime_error("failed to parse Google client secrets " +
                                     candidate.string() + ": " + err.what());
        }

        const nlohmann::json* section = &raw;
        if (raw.contains("installed") && raw["installed"].is_object()) {
            section = &raw["installed"];
        } else if (raw.contains("web") && raw["web"].is_object()) {
            section = &raw["web"];
        }
        if (section->is_object()) {
            const std::string cid = trim(section->value("client_id", std::string{}));
            const std::string csec =
                trim(section->value("client_secret", std::string{}));
            if (!cid.empty()) return {cid, csec};
        }
    }

    std::string searched;
    for (std::size_t i = 0; i < candidates.size(); ++i) {
        if (i > 0) searched += ", ";
        searched += candidates[i].string();
    }
    throw std::runtime_error(
        "Google OAuth client credentials not found; set SONIT_GOOGLE_CLIENT_ID "
        "or place Desktop OAuth JSON at one of: " +
        searched);
}

GoogleAuthManager::GoogleAuthManager(
    const std::atomic<bool>* cancel,
    std::filesystem::path explicit_secrets_path)
    : cancel_(cancel),
      token_path_(default_google_token_path()),
      explicit_secrets_path_(std::move(explicit_secrets_path)),
      auth_url_(env_var("SONIT_GOOGLE_AUTH_URL")),
      token_url_(env_var("SONIT_GOOGLE_TOKEN_URL")),
      userinfo_url_(env_var("SONIT_GOOGLE_USERINFO_URL")),
      timeout_(parse_timeout_seconds()),
      insecure_tls_(insecure_tls_enabled()) {
    if (auth_url_.empty()) auth_url_ = kDefaultAuthUrl;
    if (token_url_.empty()) token_url_ = kDefaultTokenUrl;
    if (userinfo_url_.empty()) userinfo_url_ = kDefaultUserinfoUrl;
}

bool GoogleAuthManager::has_tokens() const {
    std::error_code ec;
    return std::filesystem::is_regular_file(token_path_, ec);
}

nlohmann::json GoogleAuthManager::load_tokens_locked() const {
    if (!has_tokens()) {
        throw std::runtime_error(
            "not signed in to Google; press 'g' in SONIT or run --google-login");
    }
    std::ifstream input(token_path_);
    if (!input) {
        throw std::runtime_error("failed to read Google tokens file");
    }
    nlohmann::json data;
    try {
        input >> data;
    } catch (const nlohmann::json::exception& err) {
        throw std::runtime_error(std::string("failed to parse Google tokens: ") +
                                 err.what());
    }
    if (!data.is_object() ||
        trim(data.value("access_token", std::string{})).empty()) {
        throw std::runtime_error(
            "invalid Google token file; sign in again with 'g' or --google-login");
    }
    return data;
}

GoogleAccountInfo GoogleAuthManager::account_info() {
    std::lock_guard lock(mutex_);
    GoogleAccountInfo info;
    info.token_path = token_path_.string();
    info.has_tokens = has_tokens();
    if (!info.has_tokens) return info;

    if (!tokens_loaded_) {
        try {
            tokens_ = load_tokens_locked();
            tokens_loaded_ = true;
        } catch (const std::exception&) {
            return info;
        }
    }
    info.email = tokens_.value("email", std::string{});
    info.name = tokens_.value("name", std::string{});
    info.expires_at = tokens_.value("expires_at", 0.0);
    info.has_refresh_token =
        !trim(tokens_.value("refresh_token", std::string{})).empty();
    return info;
}

nlohmann::json GoogleAuthManager::post_token(
    const std::vector<std::pair<std::string, std::string>>& form) {
    HttpRequestOptions opts;
    opts.headers = {
        {"Content-Type", "application/x-www-form-urlencoded"},
        {"Accept", "application/json"},
    };
    opts.timeout_seconds = timeout_;
    opts.insecure_tls = insecure_tls_;
    opts.cancel = cancel_;

    const HttpResponse resp = http_post(token_url_, build_query(form), opts);
    if (resp.status < 200 || resp.status >= 300) {
        std::string detail;
        try {
            const auto err_json = nlohmann::json::parse(resp.body);
            if (err_json.is_object()) {
                detail = err_json.value(
                    "error_description",
                    err_json.value("error", std::string{}));
            }
        } catch (...) {
        }
        const std::string suffix = detail.empty() ? "" : (": " + detail);
        throw std::runtime_error("Google OAuth token request failed (HTTP " +
                                 std::to_string(resp.status) + suffix + ")");
    }

    nlohmann::json payload;
    try {
        payload = nlohmann::json::parse(resp.body);
    } catch (const nlohmann::json::exception& err) {
        throw std::runtime_error(
            std::string("Google OAuth returned invalid JSON: ") + err.what());
    }
    if (!payload.is_object() ||
        trim(payload.value("access_token", std::string{})).empty()) {
        throw std::runtime_error(
            "Google OAuth response did not include an access_token");
    }
    return payload;
}

nlohmann::json GoogleAuthManager::fetch_userinfo(
    const std::string& access_token) {
    try {
        HttpRequestOptions opts;
        opts.headers = {
            {"Authorization", "Bearer " + access_token},
            {"Accept", "application/json"},
        };
        opts.timeout_seconds = timeout_;
        opts.insecure_tls = insecure_tls_;
        opts.cancel = cancel_;

        const HttpResponse resp = http_get(userinfo_url_, opts);
        if (resp.status >= 200 && resp.status < 300) {
            const auto data = nlohmann::json::parse(resp.body);
            if (data.is_object()) return data;
        }
    } catch (...) {
    }
    return nlohmann::json::object();
}

std::pair<std::string, std::string> GoogleAuthManager::credentials_for_refresh(
    const nlohmann::json& tokens) const {
    try {
        return load_google_client_config(explicit_secrets_path_);
    } catch (const std::exception&) {
        const std::string cid = trim(tokens.value("client_id", std::string{}));
        const std::string csec =
            trim(tokens.value("client_secret", std::string{}));
        if (!cid.empty()) return {cid, csec};
        throw;
    }
}

std::string GoogleAuthManager::get_access_token(bool force_refresh) {
    std::lock_guard lock(mutex_);
    if (!tokens_loaded_) {
        tokens_ = load_tokens_locked();
        tokens_loaded_ = true;
    }

    const double now = now_unix();
    const double expires_at = tokens_.value("expires_at", 0.0);
    if (!force_refresh && expires_at > now + 60.0) {
        return tokens_.at("access_token").get<std::string>();
    }

    const std::string refresh_token =
        trim(tokens_.value("refresh_token", std::string{}));
    if (refresh_token.empty()) {
        if (!force_refresh && expires_at > now) {
            return tokens_.at("access_token").get<std::string>();
        }
        throw std::runtime_error(
            "Google access token expired and no refresh_token is stored; "
            "press 'g' or run --google-login");
    }

    const auto [client_id, client_secret] = credentials_for_refresh(tokens_);
    std::vector<std::pair<std::string, std::string>> form = {
        {"grant_type", "refresh_token"},
        {"refresh_token", refresh_token},
        {"client_id", client_id},
    };
    if (!client_secret.empty()) {
        form.emplace_back("client_secret", client_secret);
    }

    const auto refreshed = post_token(form);
    const int expires_in = refreshed.value("expires_in", 3600);
    tokens_["access_token"] = refreshed.at("access_token").get<std::string>();
    tokens_["expires_at"] = now + static_cast<double>(expires_in);
    if (refreshed.contains("refresh_token") &&
        refreshed["refresh_token"].is_string() &&
        !refreshed["refresh_token"].get<std::string>().empty()) {
        tokens_["refresh_token"] = refreshed["refresh_token"];
    }
    if (refreshed.contains("scope") && refreshed["scope"].is_string()) {
        tokens_["scope"] = refreshed["scope"];
    }

    write_secure_json(token_path_, tokens_);
    return tokens_.at("access_token").get<std::string>();
}

GoogleLoginResult GoogleAuthManager::login_interactive(
    bool open_browser, int timeout_seconds,
    std::function<void(const std::string&)> on_auth_url) {
    const auto [client_id, client_secret] =
        load_google_client_config(explicit_secrets_path_);

    const std::string verifier = random_urlsafe(48);
    const std::string challenge = sha256_base64url(verifier);
    const std::string expected_state = random_urlsafe(24);

    const int listen_fd = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (listen_fd < 0) {
        throw std::runtime_error("socket() failed for OAuth callback");
    }

    auto close_listen = [&]() {
        if (listen_fd >= 0) ::close(listen_fd);
    };

    int reuse = 1;
    ::setsockopt(listen_fd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(0);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

    if (::bind(listen_fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) !=
            0 ||
        ::listen(listen_fd, 4) != 0) {
        const int err = errno;
        close_listen();
        throw std::runtime_error("failed to bind OAuth loopback listener: " +
                                 std::string(std::strerror(err)));
    }

    socklen_t addr_len = sizeof(addr);
    if (::getsockname(listen_fd, reinterpret_cast<sockaddr*>(&addr),
                      &addr_len) != 0) {
        close_listen();
        throw std::runtime_error("getsockname() failed for OAuth listener");
    }
    const std::uint16_t port = ntohs(addr.sin_port);
    const std::string redirect_uri =
        "http://127.0.0.1:" + std::to_string(port) + "/oauth2callback";

    const std::string authorize_url =
        auth_url_ + "?" +
        build_query({
            {"response_type", "code"},
            {"client_id", client_id},
            {"redirect_uri", redirect_uri},
            {"scope", kYouTubeScopes},
            {"access_type", "offline"},
            {"prompt", "consent"},
            {"code_challenge", challenge},
            {"code_challenge_method", "S256"},
            {"state", expected_state},
        });

    if (on_auth_url) on_auth_url(authorize_url);
    if (open_browser) launch_oauth_browser(authorize_url);

    std::string auth_code;
    std::string auth_error;
    const auto deadline = std::chrono::steady_clock::now() +
                          std::chrono::seconds(std::max(1, timeout_seconds));

    while (auth_code.empty() && auth_error.empty()) {
        if (cancel_ && cancel_->load()) {
            close_listen();
            throw std::runtime_error("Google sign-in cancelled");
        }
        const auto now = std::chrono::steady_clock::now();
        if (now >= deadline) {
            close_listen();
            throw std::runtime_error(
                "timed out waiting for Google sign-in callback");
        }

        pollfd pfd{};
        pfd.fd = listen_fd;
        pfd.events = POLLIN;
        const int ready = ::poll(&pfd, 1, 200);
        if (ready <= 0) continue;

        const int client_fd = ::accept4(listen_fd, nullptr, nullptr, SOCK_CLOEXEC);
        if (client_fd < 0) continue;

        std::string req_buf;
        char chunk[2048];
        pollfd rpfd{client_fd, POLLIN, 0};
        if (::poll(&rpfd, 1, 2000) > 0) {
            const ssize_t n = ::recv(client_fd, chunk, sizeof(chunk), 0);
            if (n > 0) req_buf.append(chunk, static_cast<std::size_t>(n));
        }

        const std::size_t line_end = req_buf.find("\r\n");
        const std::string_view first_line =
            line_end == std::string::npos
                ? std::string_view(req_buf)
                : std::string_view(req_buf).substr(0, line_end);

        std::string_view target;
        const std::size_t sp1 = first_line.find(' ');
        if (sp1 != std::string_view::npos) {
            const std::size_t sp2 = first_line.find(' ', sp1 + 1);
            if (sp2 != std::string_view::npos) {
                target = first_line.substr(sp1 + 1, sp2 - sp1 - 1);
            }
        }

        const std::size_t qpos = target.find('?');
        const std::string_view path =
            qpos == std::string_view::npos ? target : target.substr(0, qpos);
        const std::string_view query =
            qpos == std::string_view::npos ? std::string_view{}
                                           : target.substr(qpos + 1);

        if (path != "/oauth2callback") {
            send_http_reply(client_fd, 404, "Not Found",
                            "<p>Not found.</p>");
            ::close(client_fd);
            continue;
        }

        const auto params = parse_query_string(query);
        const auto get_param = [&](const std::string& key) -> std::string {
            auto it = params.find(key);
            return it == params.end() ? std::string{} : it->second;
        };

        const std::string state = get_param("state");
        const std::string err = get_param("error");
        const std::string code = get_param("code");

        if (state != expected_state) {
            auth_error = "OAuth state mismatch";
            send_http_reply(
                client_fd, 400, "Bad Request",
                "<h2>SONIT Sign-In Failed</h2><p>State mismatch. Please retry.</p>");
        } else if (!err.empty()) {
            auth_error = err;
            send_http_reply(
                client_fd, 400, "Bad Request",
                "<h2>SONIT Sign-In Cancelled</h2><p>Google returned: " +
                    html_escape(err) + "</p>");
        } else if (code.empty()) {
            auth_error = "missing authorization code";
            send_http_reply(
                client_fd, 400, "Bad Request",
                "<h2>SONIT Sign-In Failed</h2><p>Missing authorization code.</p>");
        } else {
            auth_code = code;
            send_http_reply(
                client_fd, 200, "OK",
                "<h2>Signed in to SONIT</h2>"
                "<p>Google authorization succeeded. You can close this tab and "
                "return to your terminal.</p>");
        }
        ::close(client_fd);
    }

    close_listen();

    if (!auth_error.empty()) {
        throw std::runtime_error("Google sign-in failed: " + auth_error);
    }

    std::vector<std::pair<std::string, std::string>> form = {
        {"grant_type", "authorization_code"},
        {"code", auth_code},
        {"redirect_uri", redirect_uri},
        {"client_id", client_id},
        {"code_verifier", verifier},
    };
    if (!client_secret.empty()) {
        form.emplace_back("client_secret", client_secret);
    }

    const auto token_payload = post_token(form);
    const double now = now_unix();
    const int expires_in = token_payload.value("expires_in", 3600);
    const std::string access_token =
        token_payload.at("access_token").get<std::string>();
    const auto userinfo = fetch_userinfo(access_token);

    nlohmann::json stored = {
        {"access_token", access_token},
        {"refresh_token", token_payload.value("refresh_token", std::string{})},
        {"token_type", token_payload.value("token_type", std::string{"Bearer"})},
        {"scope", token_payload.value("scope", std::string{kYouTubeScopes})},
        {"expires_at", now + static_cast<double>(expires_in)},
        {"client_id", client_id},
        {"email", userinfo.value("email", std::string{})},
        {"name", userinfo.value("name", std::string{})},
    };
    if (!client_secret.empty()) stored["client_secret"] = client_secret;

    {
        std::lock_guard lock(mutex_);
        tokens_ = stored;
        tokens_loaded_ = true;
        write_secure_json(token_path_, stored);
    }

    return GoogleLoginResult{
        true,
        stored.value("email", std::string{}),
        stored.value("name", std::string{}),
        token_path_.string(),
    };
}

bool GoogleAuthManager::logout() {
    std::lock_guard lock(mutex_);
    tokens_ = nlohmann::json();
    tokens_loaded_ = false;
    std::error_code ec;
    return std::filesystem::remove(token_path_, ec);
}

} // namespace sonit::hybrid

