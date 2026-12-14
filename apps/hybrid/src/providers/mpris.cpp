#include "mpris.hpp"

#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

#include <array>
#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <stdexcept>
#include <vector>

namespace sonit::hybrid {
namespace {

constexpr std::array<const char*, 9> kPreferredPlayers = {
    "youtube-music", "pear-desktop", "chromium", "chrome", "brave",
    "vivaldi",       "edge",         "firefox",  "mozilla",
};

std::string find_in_path(const std::string& executable) {
    const std::string path_env = env_var("PATH");
    std::size_t pos = 0;
    while (pos <= path_env.size()) {
        const std::size_t colon = path_env.find(':', pos);
        const std::string dir =
            colon == std::string::npos ? path_env.substr(pos)
                                       : path_env.substr(pos, colon - pos);
        if (!dir.empty()) {
            const std::filesystem::path candidate =
                std::filesystem::path(dir) / executable;
            if (::access(candidate.c_str(), X_OK) == 0) {
                return candidate.string();
            }
        }
        if (colon == std::string::npos) break;
        pos = colon + 1;
    }
    return {};
}

struct CommandResult {
    int exit_code = -1;
    std::string stdout_text;
};

CommandResult run_capture(const std::vector<std::string>& args,
                          int timeout_ms = 2500) {
    CommandResult res;
    if (args.empty()) return res;

    int pipefd[2]{-1, -1};
    if (::pipe2(pipefd, O_CLOEXEC) != 0) return res;

    const pid_t pid = ::fork();
    if (pid < 0) {
        ::close(pipefd[0]);
        ::close(pipefd[1]);
        return res;
    }

    if (pid == 0) {
        const int devnull = ::open("/dev/null", O_RDWR);
        if (devnull >= 0) {
            ::dup2(devnull, STDIN_FILENO);
            ::dup2(devnull, STDERR_FILENO);
            if (devnull > STDERR_FILENO) ::close(devnull);
        }
        ::dup2(pipefd[1], STDOUT_FILENO);
        ::close(pipefd[0]);
        ::close(pipefd[1]);

        std::vector<char*> argv;
        argv.reserve(args.size() + 1);
        for (const auto& part : args) {
            argv.push_back(const_cast<char*>(part.c_str()));
        }
        argv.push_back(nullptr);
        ::execvp(argv[0], argv.data());
        ::_exit(127);
    }

    ::close(pipefd[1]);
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);

    char buf[2048];
    bool timed_out = false;
    while (true) {
        const auto now = std::chrono::steady_clock::now();
        if (now >= deadline) {
            timed_out = true;
            break;
        }
        const int remaining = static_cast<int>(
            std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now)
                .count());
        pollfd pfd{pipefd[0], POLLIN, 0};
        const int ready = ::poll(&pfd, 1, std::max(1, remaining));
        if (ready < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (ready == 0) {
            timed_out = true;
            break;
        }
        const ssize_t n = ::read(pipefd[0], buf, sizeof(buf));
        if (n <= 0) break;
        res.stdout_text.append(buf, static_cast<std::size_t>(n));
        if (res.stdout_text.size() > 65536) break;
    }
    ::close(pipefd[0]);

    if (timed_out) {
        ::kill(pid, SIGKILL);
        int status = 0;
        while (::waitpid(pid, &status, 0) < 0 && errno == EINTR) {
        }
        res.exit_code = 124;
        return res;
    }

    int status = 0;
    while (::waitpid(pid, &status, 0) < 0 && errno == EINTR) {
    }
    if (WIFEXITED(status)) res.exit_code = WEXITSTATUS(status);
    res.stdout_text = trim(res.stdout_text);
    return res;
}

double micros_to_seconds(std::string_view raw) {
    const std::string cleaned = trim(raw);
    if (cleaned.empty()) return 0.0;
    try {
        const double val = std::stod(cleaned);
        return val > 0.0 ? val / 1000000.0 : 0.0;
    } catch (...) {
        return 0.0;
    }
}

} // namespace

std::string validate_handoff_url(const std::string& url) {
    if (!url.starts_with("https://")) {
        throw std::invalid_argument("refusing to open non-official URL: " +
                                    url);
    }
    const std::string_view rest = std::string_view(url).substr(8);
    const std::size_t slash = rest.find('/');
    const std::string_view host =
        slash == std::string_view::npos ? rest : rest.substr(0, slash);
    if (host != "music.youtube.com" && host != "www.youtube.com" &&
        host != "youtube.com") {
        throw std::invalid_argument("refusing to open non-official URL: " +
                                    url);
    }
    return url;
}

std::string open_official_player(const std::string& url) {
    const std::string safe_url = validate_handoff_url(url);
    const std::string custom = env_var("SONIT_OPEN_CMD");
    std::vector<std::string> cmd;
    if (!custom.empty()) {
        cmd = split_command(custom);
    } else {
        const std::string xdg = find_in_path("xdg-open");
        if (xdg.empty()) {
            throw std::runtime_error(
                "xdg-open not found; set SONIT_OPEN_CMD to your browser");
        }
        cmd = {xdg};
    }
    cmd.push_back(safe_url);

    const pid_t pid = ::fork();
    if (pid < 0) {
        throw std::runtime_error("fork failed while opening official player");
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
        argv.reserve(cmd.size() + 1);
        for (const auto& part : cmd) {
            argv.push_back(const_cast<char*>(part.c_str()));
        }
        argv.push_back(nullptr);
        ::execvp(argv[0], argv.data());
        ::_exit(127);
    }
    return safe_url;
}

MprisController::MprisController()
    : preferred_player_(env_var("SONIT_MPRIS_PLAYER")) {}

bool MprisController::has_playerctl() const {
    return !find_in_path("playerctl").empty();
}

std::string MprisController::select_player() const {
    if (!preferred_player_.empty()) return preferred_player_;
    const std::string bin = find_in_path("playerctl");
    if (bin.empty()) return {};

    const auto res = run_capture({bin, "--list-all"});
    if (res.exit_code != 0 || res.stdout_text.empty()) return {};

    std::vector<std::string> players;
    std::size_t pos = 0;
    while (pos <= res.stdout_text.size()) {
        const std::size_t nl = res.stdout_text.find('\n', pos);
        const std::string line =
            trim(nl == std::string::npos
                     ? std::string_view(res.stdout_text).substr(pos)
                     : std::string_view(res.stdout_text).substr(pos, nl - pos));
        if (!line.empty()) players.push_back(line);
        if (nl == std::string::npos) break;
        pos = nl + 1;
    }
    if (players.empty()) return {};

    for (const char* needle : kPreferredPlayers) {
        for (const auto& candidate : players) {
            if (to_lower(candidate).find(needle) != std::string::npos) {
                return candidate;
            }
        }
    }
    return players.front();
}

MprisStatus MprisController::status() const {
    MprisStatus out;
    const std::string bin = find_in_path("playerctl");
    out.available = !bin.empty();
    if (!out.available) return out;

    const std::string player = select_player();
    if (player.empty()) return out;
    out.player = player;

    const auto res = run_capture(
        {bin, "--player", player, "metadata", "--format",
         "{{status}}\t{{title}}\t{{artist}}\t{{position}}\t{{mpris:length}}"});
    if (res.exit_code != 0 || res.stdout_text.empty()) return out;

    std::array<std::string, 5> parts{};
    std::size_t pos = 0;
    for (std::size_t i = 0; i < 5 && pos <= res.stdout_text.size(); ++i) {
        const std::size_t tab = res.stdout_text.find('\t', pos);
        if (tab == std::string::npos) {
            parts[i] = res.stdout_text.substr(pos);
            break;
        }
        parts[i] = res.stdout_text.substr(pos, tab - pos);
        pos = tab + 1;
    }

    out.active = true;
    out.status = trim(parts[0]).empty() ? "Stopped" : trim(parts[0]);
    out.title = trim(parts[1]);
    out.artist = trim(parts[2]);
    out.position = micros_to_seconds(parts[3]);
    out.duration = micros_to_seconds(parts[4]);
    return out;
}

std::string MprisController::control(const std::string& action) const {
    std::string mapped;
    if (action == "play_pause") mapped = "play-pause";
    else if (action == "play") mapped = "play";
    else if (action == "pause") mapped = "pause";
    else if (action == "next") mapped = "next";
    else if (action == "previous") mapped = "previous";
    else {
        throw std::invalid_argument("unknown MPRIS action: " + action);
    }

    const std::string bin = find_in_path("playerctl");
    if (bin.empty()) {
        throw std::runtime_error("playerctl is not installed");
    }
    const std::string player = select_player();
    if (player.empty()) {
        throw std::runtime_error(
            "no active browser/MPRIS player found; open a track in YouTube "
            "Music first");
    }

    const auto res = run_capture({bin, "--player", player, mapped});
    if (res.exit_code != 0) {
        throw std::runtime_error("MPRIS command '" + mapped + "' failed for " +
                                 player);
    }
    return player;
}

} // namespace sonit::hybrid

