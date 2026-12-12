#include "session.hpp"

#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <poll.h>
#include <stdexcept>
#include <string_view>
#include <system_error>
#include <sys/signalfd.h>
#include <sys/stat.h>
#include <termios.h>
#include <unistd.h>

namespace sonit::terminal {
namespace {
void fail(const char* operation) {
    throw std::system_error(errno, std::generic_category(), operation);
}

bool emit(std::string_view bytes) {
    while (!bytes.empty()) {
        auto count = write(STDOUT_FILENO, bytes.data(), bytes.size());
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) return false;
        bytes.remove_prefix(static_cast<size_t>(count));
    }
    return true;
}

struct Signals {
    sigset_t previous{};
    int fd;

    Signals() {
        sigset_t watched;
        sigemptyset(&watched);
        for (auto sig : {SIGTERM, SIGINT, SIGHUP, SIGQUIT, SIGTSTP})
            sigaddset(&watched, sig);
        fd = signalfd(-1, &watched, SFD_CLOEXEC);
        if (fd < 0) fail("signalfd");
        if (sigprocmask(SIG_BLOCK, &watched, &previous) < 0) {
            const int error = errno;
            close(fd);
            throw std::system_error(error, std::generic_category(), "sigprocmask");
        }
    }

    ~Signals() {
        close(fd);
        sigprocmask(SIG_SETMASK, &previous, nullptr);
    }
};

struct Session {
    termios saved{};
    bool raw = false;
    bool screen = false;

    void enter() {
        struct stat input{}, output{};
        const char* term = std::getenv("TERM");
        if (!isatty(0) || !isatty(1) || fstat(0, &input) || fstat(1, &output)
            || input.st_rdev != output.st_rdev || (term && std::string_view(term) == "dumb"))
            throw std::runtime_error("open SONIT in an interactive ANSI terminal");
        if (tcgetattr(0, &saved) < 0) fail("read terminal settings");
        termios settings = saved;
        cfmakeraw(&settings);
        if (tcsetattr(0, TCSANOW, &settings) < 0) fail("enter raw mode");
        raw = true;
        screen = true;
        if (!emit("\033[?1049h\033[?25l\033[H\033[1mSONIT\033[0m\r\nCtrl+C to exit"))
            fail("open terminal screen");
    }

    ~Session() {
        if (screen) emit("\033[0m\033[?25h\033[?1049l");
        if (raw)
            while (tcsetattr(0, TCSANOW, &saved) < 0 && errno == EINTR) {}
    }
};

bool await_suspend_or_exit(int signal_fd) {
    pollfd sources[] = {{signal_fd, POLLIN, 0}, {0, POLLIN, 0}};
    for (;;) {
        if (poll(sources, 2, -1) < 0) {
            if (errno == EINTR) continue;
            fail("wait for terminal input");
        }
        if (sources[0].revents & POLLIN) {
            signalfd_siginfo info{};
            if (read(signal_fd, &info, sizeof(info)) != sizeof(info)) fail("read signal");
            return info.ssi_signo == SIGTSTP;
        }
        if (sources[1].revents & (POLLERR | POLLHUP | POLLNVAL)) return false;
        if (sources[1].revents & POLLIN) {
            char data[256];
            auto count = read(0, data, sizeof(data));
            if (count < 0 && errno == EINTR) continue;
            if (count < 0) fail("read terminal input");
            if (count == 0) return false;
            for (char key : std::string_view(data, count)) {
                if (key == 3) return false;
                if (key == 26) return true;
            }
        }
    }
}
}

void run_session() {
    Signals signals;
    for (;;) {
        {
            Session session;
            session.enter();
            if (!await_suspend_or_exit(signals.fd)) return;
        }
        raise(SIGSTOP);
    }
}
}
