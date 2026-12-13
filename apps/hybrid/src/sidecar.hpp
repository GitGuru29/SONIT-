#pragma once

#include <nlohmann/json.hpp>

#include <atomic>
#include <chrono>
#include <future>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace sonit::hybrid {

// Owns a long-lived worker process and speaks line-delimited JSON to it.
//
// Every request carries a unique integer "id". The reader thread matches
// replies by id and fulfils the corresponding promise, so callers can block
// on a single request without serialising unrelated ones. A reply with
// "ok": false is surfaced as a std::runtime_error.
class Sidecar {
public:
    explicit Sidecar(std::vector<std::string> command);
    ~Sidecar();

    Sidecar(const Sidecar&) = delete;
    Sidecar& operator=(const Sidecar&) = delete;

    void start();
    void stop();

    bool running() const noexcept { return running_.load(); }

    // Sends one request and returns its "result" object on success.
    // Throws on a broken pipe, a timeout, or a failed command.
    nlohmann::json request(
        nlohmann::json payload,
        std::chrono::milliseconds timeout = std::chrono::seconds(30));

private:
    void reader_loop();
    void fail_all(const std::string& message);
    void set_error(const std::string& message);

    std::vector<std::string> command_;
    int pid_{-1};
    int to_child_{-1};
    int from_child_{-1};

    std::mutex write_mutex_;
    std::mutex pending_mutex_;
    std::unordered_map<long long, std::promise<nlohmann::json>> pending_;
    std::mutex error_mutex_;
    std::string last_error_;
    std::atomic<long long> next_id_{1};
    std::atomic<bool> running_{false};

    std::jthread reader_;
};

} // namespace sonit::hybrid
