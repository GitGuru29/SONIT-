#include "session.hpp"
#include "demo_cover.hpp"
#include "application/demo_playback.hpp"
#include "terminal/components/palette.hpp"
#include <optional>
#include <utility>
#include "terminal/input/keyboard.hpp"

#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <poll.h>
#include <stdexcept>
#include <string>
#include <sys/ioctl.h>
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
        for (auto sig : {SIGTERM, SIGINT, SIGHUP, SIGQUIT, SIGTSTP, SIGWINCH})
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

struct Dimensions {
    unsigned short rows{};
    unsigned short columns{};
    bool operator==(const Dimensions&) const = default;
};

struct Session {
    Session(DemoPlayback* fixture, uint32_t image_id) : demo(fixture), cover(image_id) {}
    DemoPlayback* demo;
    KittyProbe graphics;
    KittyCover cover;
    std::optional<PlaybackSnapshot> last_playback;
    Dimensions viewport{};
    std::optional<Frame> presented;
    HitMap hits;
    Palette palette;

    bool playing() const { return demo && demo->snapshot(Keyboard::Clock::now()).playing; }

    bool activate(Control action) {
        bool from_palette = palette.mode == Overlay::Palette;
        if (from_palette && action != Control::Back) palette.remember(action);
        switch (action) {
        case Control::Exit:
            if (!from_palette) return true;
            palette.open(Overlay::ConfirmExit);
            break;
        case Control::ConfirmExit: return true;
        case Control::TogglePlayback:
            if (demo) demo->toggle(Keyboard::Clock::now());
            palette.open(Overlay::Closed);
            break;
        case Control::Commands: palette.open(Overlay::Palette); break;
        case Control::Help: palette.open(Overlay::Help); break;
        case Control::Back: palette.open(Overlay::Closed); break;
        }
        draw();
        return false;
    }

    ColorMode colors = terminal_colors();
    bool mouse = false;
    bool exit_focused = false;

    void resize() {
        winsize size{};
        if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &size) < 0) fail("read terminal dimensions");
        Dimensions next{size.ws_row, size.ws_col};
        if (next == viewport) return;
        if (!emit(cover.place({}))) fail("hide cover");
        viewport = next;
        draw();
    }

    void draw() {
        const auto next = viewport;
        if (!next.rows || !next.columns) {
            hits.clear();
            presented.reset();
            return;
        }

        if (next.rows == 1) exit_focused = false;
        PlayerView view{{}, {}, exit_focused};
        view.image_ready = cover.ready();
        if (demo) {
            view.playback = demo->snapshot(Keyboard::Clock::now());
            view.title = view.playback->title;
            view.artist = view.playback->artist;
        }
        auto scene = palette.mode == Overlay::Closed
            ? compose_player(next.rows, next.columns, colors, view)
            : palette.compose(next.rows, next.columns, colors, demo != nullptr, playing());
        if (!emit(scene.frame.diff(presented ? &*presented : nullptr,
                                  graphics.support() == GraphicsSupport::Available))) fail("draw terminal screen");
        if (scene.cover && graphics.support() == GraphicsSupport::Available &&
            !emit(cover.upload(cover_sha256, cover_png_base64))) fail("upload cover");
        if (!emit(cover.place(scene.cover))) fail("place cover");
        presented = std::move(scene.frame);
        hits = std::move(scene.hits);
        last_playback = view.playback;
    }

    termios saved{};
    bool raw = false;
    bool screen = false;

    void enter(bool plain, uint32_t query_id) {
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
        if (!emit("\033[?1049h\033[?25l"))
            fail("open terminal screen");
        mouse = supports_sgr_mouse();
        if (mouse && !emit("\033[?1006h\033[?1000h")) fail("enable mouse input");
        std::string_view terminal = term ? term : "";
        if (!plain && !terminal.empty() && terminal != "linux" && !terminal.starts_with("vt")
            && !emit(graphics.begin(query_id, KittyProbe::Clock::now())))
            fail("query terminal graphics");
        resize();
    }

    ~Session() {
        emit(cover.release());
        if (mouse) emit("\033[?1000l\033[?1006l");
        if (screen) emit("\033[0m\033[?25h\033[?1049l");
        if (raw)
            while (tcsetattr(0, TCSANOW, &saved) < 0 && errno == EINTR) {}
    }
};

bool await_suspend_or_exit(int signal_fd, Session& session) {
    Keyboard keyboard;
    pollfd sources[] = {{signal_fd, POLLIN, 0}, {0, POLLIN, 0}};
    for (;;) {
        auto now = Keyboard::Clock::now();
        int timeout = keyboard.timeout_ms(now);
        int probe_timeout = session.graphics.timeout_ms(now);
        if (probe_timeout >= 0 && (timeout < 0 || probe_timeout < timeout)) timeout = probe_timeout;
        if (session.demo && session.viewport.rows && session.viewport.columns) {
            auto state = session.demo->snapshot(now);
            if (!session.last_playback || state.elapsed != session.last_playback->elapsed ||
                state.playing != session.last_playback->playing) session.draw();
            int tick = session.demo->timeout_ms(now);
            if (tick >= 0 && (timeout < 0 || tick < timeout)) timeout = tick;
        }
        if (poll(sources, 2, timeout) < 0) {
            if (errno == EINTR) continue;
            fail("wait for terminal input");
        }
        if (sources[0].revents & POLLIN) {
            signalfd_siginfo info{};
            if (read(signal_fd, &info, sizeof(info)) != sizeof(info)) fail("read signal");
            if (info.ssi_signo == SIGWINCH)
                session.resize();
            else
                return info.ssi_signo == SIGTSTP;
        }
        if (sources[1].revents & (POLLERR | POLLHUP | POLLNVAL)) return false;
        char data[256];
        std::string_view input;
        if (sources[1].revents & POLLIN) {
            auto count = read(0, data, sizeof(data));
            if (count < 0 && errno == EINTR) continue;
            if (count < 0) fail("read terminal input");
            if (count == 0) return false;
            input = std::string_view(data, count);
        }
        for (const auto& event : keyboard.read(input, Keyboard::Clock::now())) {
            if (const auto* key = std::get_if<KeyEvent>(&event)) {
                if (key->key == Key::Interrupt) return false;
                if (key->key == Key::Suspend) return true;
                if (session.palette.mode != Overlay::Closed) {
                    auto action = session.palette.key(*key, session.demo != nullptr, session.playing());
                    if (action) {
                        if (session.activate(*action)) return false;
                    } else session.draw();
                    continue;
                }
                if (key->key == Key::Text && (key->text == "/" || key->text == "?")) {
                    session.activate(key->text == "/" ? Control::Commands : Control::Help);
                    continue;
                }
                if (session.demo && key->key == Key::Text && key->text == " ")
                    session.demo->toggle(Keyboard::Clock::now());
                if (key->key == Key::Tab && !session.hits.empty()) {
                    session.exit_focused = !session.exit_focused;
                    session.draw();
                }
                if (key->key == Key::Enter && session.exit_focused && !session.hits.empty())
                    return false;
            } else if (const auto* reply = std::get_if<GraphicsReply>(&event)) {
                session.graphics.receive(*reply, KittyProbe::Clock::now());
                session.cover.receive(*reply);
                session.draw();
            } else if (session.mouse) {
                const auto& mouse = std::get<MouseEvent>(event);
                if (mouse.action != MouseAction::Press || mouse.button != MouseButton::Left) continue;
                auto control = hit_test(session.hits, mouse.column, mouse.row);
                if (control && session.activate(*control)) return false;
            }
        }
    }
}
}

void run_session(bool demo, bool plain) {
    DemoPlayback fixture;
    Signals signals;
    uint32_t query_id = static_cast<uint32_t>(getpid());
    for (;;) {
        {
            uint32_t image_id = query_id | 0x80000000u;
            Session session(demo ? &fixture : nullptr, image_id);
            session.enter(plain, ++query_id);
            if (!await_suspend_or_exit(signals.fd, session)) return;
        }
        raise(SIGSTOP);
    }
}
}
