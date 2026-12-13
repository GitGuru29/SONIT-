#include "sidecar.hpp"

#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <utility>

#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

namespace sonit::hybrid {
namespace {

std::string errno_text(int code) { return std::strerror(code); }

} // namespace

Sidecar::Sidecar(std::vector<std::string> command)
    : command_(std::move(command)) {
    if (command_.empty()) throw std::invalid_argument("empty sidecar command");
}

Sidecar::~Sidecar() { stop(); }

void Sidecar::start() {
    if (running_.load()) return;
    if (pid_ >= 0) stop();

    // A dead worker must surface as EPIPE from write(), not a fatal signal.
    std::signal(SIGPIPE, SIG_IGN);

    int to_child[2]{-1, -1};
    int from_child[2]{-1, -1};
    auto close_pair = [](int pair[2]) {
        if (pair[0] >= 0) ::close(pair[0]);
        if (pair[1] >= 0) ::close(pair[1]);
        pair[0] = pair[1] = -1;
    };

    if (::pipe(to_child) != 0) {
        throw std::runtime_error("pipe() failed: " + errno_text(errno));
    }
    if (::pipe(from_child) != 0) {
        const int code = errno;
        close_pair(to_child);
        throw std::runtime_error("pipe() failed: " + errno_text(code));
    }

    const pid_t pid = ::fork();
    if (pid < 0) {
        const int code = errno;
        close_pair(to_child);
        close_pair(from_child);
        throw std::runtime_error("fork() failed: " + errno_text(code));
    }

    if (pid == 0) {
        // Child: wire our pipes onto stdin/stdout, then replace the image.
        if (::dup2(to_child[0], STDIN_FILENO) < 0 ||
            ::dup2(from_child[1], STDOUT_FILENO) < 0) {
            ::_exit(126);
        }
        close_pair(to_child);
        close_pair(from_child);

        std::vector<char*> argv;
        argv.reserve(command_.size() + 1);
        for (auto& part : command_) argv.push_back(part.data());
        argv.push_back(nullptr);

        ::execvp(argv[0], argv.data());
        const int code = errno;
        std::fprintf(stderr, "sidecar: execvp(%s): %s\n", argv[0],
                     errno_text(code).c_str());
        ::_exit(127);
    }

    // Parent keeps the write end of the request pipe and the read end of the
    // response pipe.
    ::close(to_child[0]);
    ::close(from_child[1]);
    to_child_ = to_child[1];
    from_child_ = from_child[0];
    pid_ = pid;
    running_.store(true);
    reader_ = std::jthread([this](std::stop_token) { reader_loop(); });
}

void Sidecar::stop() {
    if (pid_ < 0 && to_child_ < 0 && from_child_ < 0) return;

    running_.store(false);

    if (to_child_ >= 0) {
        ::close(to_child_);
        to_child_ = -1;
    }

    if (pid_ >= 0) {
        // Closing stdin usually ends the worker. SIGTERM covers a worker
        // blocked on something else; a well-behaved one exits either way.
        ::kill(pid_, SIGTERM);
        int status = 0;
        while (::waitpid(pid_, &status, 0) < 0 && errno == EINTR) {
        }
        pid_ = -1;
    }

    if (reader_.joinable()) reader_.join();

    if (from_child_ >= 0) {
        ::close(from_child_);
        from_child_ = -1;
    }

    fail_all("sidecar stopped");
}

nlohmann::json Sidecar::request(nlohmann::json payload,
                                std::chrono::milliseconds timeout) {
    if (!running_.load()) throw std::runtime_error("sidecar is not running");

    const long long id = next_id_.fetch_add(1);
    payload["request_id"] = id;
    std::string line = payload.dump();
    line.push_back('\n');

    std::promise<nlohmann::json> promise;
    auto future = promise.get_future();
    {
        std::lock_guard lock(pending_mutex_);
        pending_.emplace(id, std::move(promise));
    }

    {
        std::lock_guard lock(write_mutex_);
        if (to_child_ < 0) {
            std::lock_guard pending_lock(pending_mutex_);
            pending_.erase(id);
            throw std::runtime_error("sidecar pipe is closed");
        }
        std::size_t offset = 0;
        while (offset < line.size()) {
            const ssize_t written = ::write(
                to_child_, line.data() + offset, line.size() - offset);
            if (written < 0) {
                if (errno == EINTR) continue;
                const int code = errno;
                {
                    std::lock_guard pending_lock(pending_mutex_);
                    pending_.erase(id);
                }
                throw std::runtime_error("write to sidecar failed: " +
                                         errno_text(code));
            }
            offset += static_cast<std::size_t>(written);
        }
    }

    if (future.wait_for(timeout) != std::future_status::ready) {
        {
            std::lock_guard lock(pending_mutex_);
            pending_.erase(id);
        }
        throw std::runtime_error("sidecar request timed out");
    }

    const nlohmann::json message = future.get();
    if (auto result = message.find("result"); result != message.end())
        return *result;
    return nlohmann::json::object();
}

void Sidecar::reader_loop() {
    std::string buffer;
    char chunk[4096];

    while (running_.load()) {
        const ssize_t count = ::read(from_child_, chunk, sizeof chunk);
        if (count == 0) break;
        if (count < 0) {
            if (errno == EINTR) continue;
            set_error("read from sidecar failed: " + errno_text(errno));
            break;
        }
        buffer.append(chunk, static_cast<std::size_t>(count));

        std::size_t newline = 0;
        while ((newline = buffer.find('\n')) != std::string::npos) {
            std::string line = buffer.substr(0, newline);
            buffer.erase(0, newline + 1);
            if (line.empty()) continue;

            nlohmann::json message;
            try {
                message = nlohmann::json::parse(line);
            } catch (const nlohmann::json::exception&) {
                // Diagnostics on stdout are a worker bug; keep reading.
                continue;
            }

            if (!message.is_object() || !message.contains("request_id") ||
                !message["request_id"].is_number_integer()) {
                continue;
            }
            const long long id = message["request_id"].get<long long>();

            std::promise<nlohmann::json> promise;
            bool claimed = false;
            {
                std::lock_guard lock(pending_mutex_);
                auto it = pending_.find(id);
                if (it != pending_.end()) {
                    promise = std::move(it->second);
                    pending_.erase(it);
                    claimed = true;
                }
            }
            if (!claimed) continue;

            const bool ok = message.value("ok", false);
            try {
                if (ok) {
                    promise.set_value(std::move(message));
                } else {
                    promise.set_exception(std::make_exception_ptr(
                        std::runtime_error(message.value(
                            "error", std::string("sidecar command failed")))));
                }
            } catch (const std::future_error&) {
                // Abandoned by a timeout; the reply is simply dropped.
            }
        }

        // Bound the buffer so a worker that never emits a newline cannot grow
        // it without limit.
        if (buffer.size() > 8u * 1024u * 1024u) buffer.clear();
    }

    running_.store(false);
    fail_all("sidecar closed the connection");
}

void Sidecar::fail_all(const std::string& message) {
    std::unordered_map<long long, std::promise<nlohmann::json>> pending;
    {
        std::lock_guard lock(pending_mutex_);
        pending.swap(pending_);
    }
    for (auto& [id, promise] : pending) {
        try {
            promise.set_exception(
                std::make_exception_ptr(std::runtime_error(message)));
        } catch (const std::future_error&) {
        }
    }
}

void Sidecar::set_error(const std::string& message) {
    std::lock_guard lock(error_mutex_);
    last_error_ = message;
}

} // namespace sonit::hybrid
