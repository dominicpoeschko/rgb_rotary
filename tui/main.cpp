// The ring's remote control, on RTXUI (https://github.com/ArthurSonzogni/RTXUI): connects to the
// socket uc_log_printer opens for the firmware's "control" duplex channel and speaks Protocol.hpp
// over it. By default that is the unix domain socket build/rtt_log/<target>/duplex.0.sock of
// whichever `just log` runs in this tree; a printer started with --transport tcp is reached by
// host and port.
//
//   rgb_rotary_tui                                 the running printer's unix socket
//   rgb_rotary_tui <path/to/duplex.0.sock>
//   rgb_rotary_tui <host> [port]                   TCP, port 34600 unless given
//   rgb_rotary_tui --dump [field=value ...] [socket=PATH] [until=REGEX ...]
//                                                  no screen: sets, then prints what comes back (2 s,
//                                                  or until a line matching each until=)
//   rgb_rotary_tui --render [socket=PATH] [WxH] [until=REGEX | keys=TEXT | click=TEXT ...]
//                                                  the screen once, as text, after those steps
//   rgb_rotary_tui --volume                        no screen: the ring is the PipeWire volume knob
//
// Everything the knob and the button do, plus every setting directly. The ring is the truth:
// the widgets show the State it reports, and a widget the user moves is sent as a Set.
// RGB_TUI_TRACE=<file>: every Set sent and every State received, for debugging the tui.

#include "Protocol.hpp"

#include <algorithm>
#include <arpa/inet.h>
#include <array>
#include <atomic>
#include <cctype>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <netdb.h>
#include <optional>
#include <regex>
#include <rtxui/rtxui.hpp>
#include <string>
#include <string_view>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <system_error>
#include <thread>
#include <unistd.h>
#include <utility>
#include <variant>
#include <vector>

namespace {

using namespace std::chrono_literals;

/// Where this tree's printers put their sockets (tui/CMakeLists.txt).
constexpr char const* RttLogDir = TUI_RTT_LOG_DIR;

/// The link to the ring: reconnects on its own, hands every Report to `onReport`.
class Link {
public:
    Link(std::string                                  host,
         std::string                                  port,
         std::function<void(Protocol::Report const&)> onReport,
         std::function<void()>                        onChange)
      : host_{std::move(host)}
      , port_{std::move(port)}
      , onReport_{std::move(onReport)}
      , onChange_{std::move(onChange)}
      , thread_{[this] { run(); }} {}

    ~Link() {
        stop_ = true;
        closeSocket();
        thread_.join();
    }

    [[nodiscard]] bool connected() const { return connected_; }

    void send(Protocol::Command const& command) {
        std::vector<std::byte> frame;
        if(!Protocol::Packager::pack(frame, command)) { return; }
        std::lock_guard const lock{mutex_};
        if(fd_ >= 0) { static_cast<void>(::send(fd_, frame.data(), frame.size(), MSG_NOSIGNAL)); }
    }

private:
    void closeSocket() {
        std::lock_guard const lock{mutex_};
        if(fd_ >= 0) {
            ::shutdown(fd_, SHUT_RDWR);
            ::close(fd_);
            fd_ = -1;
        }
    }

    /// `host_` with a '/' in it is a unix socket's path; empty: whichever printer of this
    /// build tree serves the "control" channel (build/rtt_log/<target>/duplex.0.sock).
    [[nodiscard]] static int openUnix(std::string const& path) {
        sockaddr_un address{};
        address.sun_family = AF_UNIX;
        if(path.size() >= sizeof(address.sun_path)) { return -1; }
        std::copy(path.begin(), path.end(), address.sun_path);
        int const fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
        if(fd < 0) { return -1; }
        if(::connect(fd, reinterpret_cast<sockaddr const*>(&address), sizeof(address)) == 0) {
            return fd;
        }
        ::close(fd);
        return -1;
    }

    [[nodiscard]] int open() const {
        if(host_.empty()) {
            std::error_code ec;
            for(auto const& target : std::filesystem::directory_iterator{RttLogDir, ec}) {
                auto const fd = openUnix((target.path() / "duplex.0.sock").string());
                if(fd >= 0) { return fd; }
            }
            return -1;
        }
        if(host_.find('/') != std::string::npos) { return openUnix(host_); }

        addrinfo hints{};
        hints.ai_family   = AF_UNSPEC;
        hints.ai_socktype = SOCK_STREAM;
        addrinfo* list    = nullptr;
        if(::getaddrinfo(host_.c_str(), port_.c_str(), &hints, &list) != 0) { return -1; }
        int fd = -1;
        for(auto const* a = list; a != nullptr; a = a->ai_next) {
            fd = ::socket(a->ai_family, a->ai_socktype, a->ai_protocol);
            if(fd < 0) { continue; }
            if(::connect(fd, a->ai_addr, a->ai_addrlen) == 0) { break; }
            ::close(fd);
            fd = -1;
        }
        ::freeaddrinfo(list);
        return fd;
    }

    void run() {
        while(!stop_) {
            auto const fd = open();
            if(fd < 0) {
                std::this_thread::sleep_for(500ms);
                continue;
            }
            {
                std::lock_guard const lock{mutex_};
                fd_ = fd;
            }
            connected_ = true;
            onChange_();
            send(Protocol::Command{Protocol::Get{.names = true}});

            std::vector<std::byte> buffer;
            std::byte              chunk[256];
            while(!stop_) {
                auto const n = ::recv(fd, chunk, sizeof(chunk), 0);
                if(n <= 0) { break; }
                buffer.insert(buffer.end(), chunk, chunk + n);
                while(!buffer.empty()) {
                    Protocol::Report report{};
                    auto const       result = Protocol::Packager::unpack(buffer, report);
                    auto const       used   = result ? result->consumed : result.error().consumed;
                    buffer.erase(buffer.begin(),
                                 buffer.begin() + static_cast<std::ptrdiff_t>(used));
                    if(result) {
                        onReport_(report);
                    } else if(used == 0) {
                        break;
                    }
                }
            }
            connected_ = false;
            closeSocket();
            onChange_();
            std::this_thread::sleep_for(500ms);
        }
    }

    std::string                                  host_;
    std::string                                  port_;
    std::function<void(Protocol::Report const&)> onReport_;
    std::function<void()>                        onChange_;
    std::mutex                                   mutex_;
    int                                          fd_{-1};
    std::atomic<bool>                            connected_{false};
    std::atomic<bool>                            stop_{false};
    std::thread                                  thread_;
};

/// What the widgets are bound to: what the ring last reported, and what a widget the user moved
/// was set to (sent at once; the next State says what the ring took). Only the UI thread
/// touches it: the link hands its reports over through RingApp's inbox.
struct Model {
    Protocol::State ring{};
    bool            haveState{false};

    std::vector<std::string> patterns{"?"};
    std::vector<std::string> palettes{"?"};
    std::vector<std::string> apps{"?"};
    std::vector<std::string> edits{"?"};

    // widget values
    int pattern{};
    int palette{};
    int app{};
    int speed{};
    int brightness{};
    int autoLevel{};
    int knob{};
    int link{};
    int ramp{};
    std::array<int, 5>
      balance{};   ///< Palette::Balance: red at full current, green and blue when dim

    void take(Protocol::State const& s) {
        ring       = s;
        haveState  = true;
        pattern    = s.pattern;
        palette    = s.palette;
        app        = s.app;
        speed      = s.speed;
        brightness = s.brightness;
        autoLevel  = s.autoLevel;
        knob       = s.knob;
        link       = s.link ? 1 : 0;
        ramp       = s.ramp;
        balance
          = {s.balanceRed, s.balanceGreen, s.balanceBlue, s.balanceGreenFloor, s.balanceBlueFull};
    }

    /// The knob as the "pc knob" app reports it: what the host is to act on.
    int lastSteps{};
    int clicks{};

    void take(Protocol::Input const& in) {
        lastSteps = in.steps;
        clicks += in.clicks;
    }

    void take(Protocol::Name const& n) {
        auto& list = n.kind == Protocol::NameKind::pattern ? patterns
                   : n.kind == Protocol::NameKind::palette ? palettes
                   : n.kind == Protocol::NameKind::app     ? apps
                                                           : edits;
        list.resize(n.count, "?");
        if(n.index < list.size()) { list[n.index] = std::string{n.view()}; }
    }
};

std::string appLine(Model const& m) {
    auto const& s     = m.ring;
    auto const  clock = [](std::uint32_t seconds) {
        char text[16];
        std::snprintf(text, sizeof(text), "%u:%02u", seconds / 60U, seconds % 60U);
        return std::string{text};
    };
    switch(s.app) {
    case 2:
        {
            static constexpr char const* States[]{"set", "running", "paused", "DONE"};
            return std::string{"timer "} + States[s.appState % 4] + ", " + clock(s.appValue)
                 + " left";
        }
    case 3:
        {
            static constexpr char const* States[]{"running", "set hours", "set minutes"};
            char                         text[32];
            auto const                   h = s.appValue / 3600U;
            std::snprintf(text,
                          sizeof(text),
                          "%02u:%02u:%02u",
                          h == 0 ? 12U : h,
                          s.appValue / 60U % 60U,
                          s.appValue % 60U);
            return std::string{"clock "} + States[s.appState % 3] + ", " + text;
        }
    case 4: return "stop the light, level " + std::to_string(s.appValue);
    case 5:
        return "simon, round " + std::to_string(s.appValue) + ", played "
             + std::to_string(s.appState);
    case 6:
        return s.appState == 0 ? "hue " + std::to_string(s.appValue * 360U / 1536U) + " deg"
                               : "white, warmth " + std::to_string(s.appValue) + "/16";
    case 7:
        return s.appState == 1 ? std::string{"spinning ..."}
             : s.appState == 2 ? "it is number " + std::to_string(s.appValue)
                               : std::to_string(s.appValue) + " parts - click to spin";
    case 8:
        {
            static constexpr char const* States[]{"click to start",
                                                  "wait for green ...",
                                                  "NOW",
                                                  "result",
                                                  "too early"};
            return std::string{States[s.appState % 5]}
                 + (s.appState == 3 ? ": " + std::to_string(s.appValue) + " ms" : std::string{});
        }
    case 9:
        return std::to_string(s.appValue) + " bpm, " + (s.appState != 0 ? "running" : "stopped");
    case 10: return clock(s.appValue) + (s.appState != 0 ? " running" : " stopped");
    case 11:
        return "found " + std::to_string(s.appValue) + ", tries this round "
             + std::to_string(s.appState);
    case 12: return (s.appState != 0 ? "game over, score " : "score ") + std::to_string(s.appValue);
    case 13:
        {
            static constexpr char const* Rhythms[]{"4-4-4-4 box", "4-7-8", "5-5 even"};
            return Rhythms[s.appState % 3];
        }
    case 14:
        return s.appState != 0 ? "off in " + std::to_string(s.appValue) + " min"
                               : "set " + std::to_string(s.appValue) + " min, click to arm";
    case 15:
        return "gauge " + std::to_string(s.appValue * 100U / 255U) + " %, last turn "
             + std::to_string(m.lastSteps) + ", clicks " + std::to_string(m.clicks);
    case 16: return "the knob is the brightness: " + std::to_string(s.brightness);
    default: return {};
    }
}

/// A report as --dump prints it, one line.
std::string dumpLine(Protocol::Report const& report) {
    static constexpr std::array<std::string_view, 4> Kinds{"pattern", "palette", "app", "edit"};
    char                                             text[512];
    if(auto const* n = std::get_if<Protocol::Name>(&report)) {
        std::snprintf(text,
                      sizeof(text),
                      "name  %-8s %2u/%u  %.*s",
                      Kinds[static_cast<std::size_t>(n->kind) % 4].data(),
                      n->index,
                      n->count,
                      static_cast<int>(n->view().size()),
                      n->view().data());
    } else if(auto const* in = std::get_if<Protocol::Input>(&report)) {
        std::snprintf(text, sizeof(text), "input steps=%d clicks=%u", in->steps, in->clicks);
    } else {
        auto const& st = std::get<Protocol::State>(report);
        auto const* s  = &st;
        std::snprintf(text,
                      sizeof(text),
                      "state on=%d app=%u pattern=%u palette=%u speed=%d brightness=%u auto=%u "
                      "knob=%u edit=%u favourite=%d link=%d balance %u/%u/%u/%u/%u mA=%u "
                      "appState=%u appValue=%u",
                      s->on,
                      s->app,
                      s->pattern,
                      s->palette,
                      s->speed,
                      s->brightness,
                      s->autoLevel,
                      s->knob,
                      s->edit,
                      s->favouriteSet,
                      s->link,
                      s->balanceRed,
                      s->balanceGreen,
                      s->balanceBlue,
                      s->balanceGreenFloor,
                      s->balanceBlueFull,
                      s->milliamps,
                      s->appState,
                      s->appValue);
    }
    return text;
}

[[nodiscard]] std::optional<std::regex> pattern(std::string_view text) {
    try {
        return std::regex{std::string{text}, std::regex::extended};
    } catch(std::regex_error const& e) {
        std::fprintf(stderr,
                     "until=%.*s: %s\n",
                     static_cast<int>(text.size()),
                     text.data(),
                     e.what());
        return std::nullopt;
    }
}

/// `--dump [field=value ...] [socket=PATH] [until=REGEX ...]`: no screen. Sends the sets, asks for
/// everything and prints what comes back, one line a report (dumpLine), and `link up` / `link
/// down` as the link comes and goes - for two seconds, or with until= until a line matching each,
/// in order, each after the one before (no time limit then: the caller says what it waits for).
/// socket=: that socket instead of this tree's printer. Exit 1: no link in two seconds (without
/// until=), 2: a bad until=.
int dump(int    argc,
         char** argv) {
    static constexpr std::array<std::string_view, 16> Fields{"pattern",
                                                             "palette",
                                                             "speed",
                                                             "brightness",
                                                             "auto",
                                                             "knob",
                                                             "app",
                                                             "on",
                                                             "favourite",
                                                             "link",
                                                             "red",
                                                             "green",
                                                             "blue",
                                                             "greenfloor",
                                                             "bluefull",
                                                             "ramp"};

    std::string             socket;
    std::vector<std::regex> untils;
    for(int i = 2; i < argc; ++i) {
        std::string_view const arg{argv[i]};
        if(arg.starts_with("socket=")) {
            socket = arg.substr(7);
            if(!socket.contains('/')) { socket = "./" + socket; }   // a path, never a host
        } else if(arg.starts_with("until=")) {
            auto p = pattern(arg.substr(6));
            if(!p) { return 2; }
            untils.push_back(std::move(*p));
        }
    }

    std::mutex              print;
    std::condition_variable matched;
    std::size_t             next = 0;   // the until= to match next
    auto const              emit = [&](std::string const& line) {
        std::scoped_lock const lock{print};
        std::printf("%s\n", line.c_str());
        std::fflush(stdout);
        if(next < untils.size() && std::regex_search(line, untils[next])) {
            ++next;
            matched.notify_all();
        }
    };
    bool up = false;   // the link's thread alone: it says up and down in turn
    Link link{socket,
              "34600",
              [&](Protocol::Report const& report) { emit(dumpLine(report)); },
              [&] {
                  up = !up;
                  emit(up ? "link up" : "link down");
              }};
    for(int tries = 0; (!untils.empty() || tries < 20) && !link.connected(); ++tries) {
        std::this_thread::sleep_for(100ms);
    }
    if(!link.connected()) {
        std::fprintf(stderr,
                     "cannot connect to the printer's duplex.0.sock - is `just log` running?\n");
        return 1;
    }
    for(int i = 2; i < argc; ++i) {
        std::string_view const arg{argv[i]};
        auto const             eq = arg.find('=');
        if(eq == std::string_view::npos) { continue; }
        for(std::size_t f = 0; f < Fields.size(); ++f) {
            if(arg.substr(0, eq) == Fields[f]) {
                link.send(Protocol::Command{
                  Protocol::Set{.field = static_cast<Protocol::Field>(f),
                                .value = std::atoi(arg.substr(eq + 1).data())}
                });
            }
        }
    }
    if(untils.empty()) {
        std::this_thread::sleep_for(2s);
        return 0;
    }
    std::unique_lock lock{print};
    matched.wait(lock, [&] { return next == untils.size(); });
    return 0;
}

/// `--volume`: no screen. Puts the ring into its "pc knob" app and makes it the volume control
/// of the default PipeWire sink (wpctl): turn for the volume, click for mute. The ring shows
/// the volume in green, in red while muted. Ends with ctrl-c; the ring stays in the app.
int volume() {
    auto const read = [](int& percent, bool& muted) {
        std::FILE* pipe = ::popen("wpctl get-volume @DEFAULT_AUDIO_SINK@ 2>/dev/null", "r");
        if(pipe == nullptr) { return false; }
        char       line[128]{};
        auto const ok = std::fgets(line, sizeof(line), pipe) != nullptr;
        ::pclose(pipe);
        double value = 0;
        if(!ok || std::sscanf(line, "Volume: %lf", &value) != 1) { return false; }
        percent = static_cast<int>(value * 100.0 + 0.5);
        muted   = std::string_view{line}.find("MUTED") != std::string_view::npos;
        return true;
    };

    std::mutex mutex;
    int        steps  = 0;
    int        clicks = 0;
    Link       link{"",
                    "34600",
                    [&](Protocol::Report const& report) {
                  if(auto const* in = std::get_if<Protocol::Input>(&report)) {
                      std::lock_guard const lock{mutex};
                      steps += in->steps;
                      clicks += in->clicks;
                  }
                    },
                    [] {}};
    for(int tries = 0; tries < 20 && !link.connected(); ++tries) {
        std::this_thread::sleep_for(100ms);
    }
    if(!link.connected()) {
        std::fprintf(
          stderr,
          "cannot connect to the printer's duplex.0.sock - is `just log` running, and no "
          "other tui?\n");
        return 1;
    }
    link.send(Protocol::Command{
      Protocol::Set{.field = Protocol::Field::app, .value = 15}
    });

    int  shown = -1;
    bool shownMuted{};
    while(true) {
        int turned  = 0;
        int pressed = 0;
        {
            std::lock_guard const lock{mutex};
            turned  = std::exchange(steps, 0);
            pressed = std::exchange(clicks, 0);
        }
        if(turned != 0) {
            std::string const command = "wpctl set-volume -l 1.0 @DEFAULT_AUDIO_SINK@ "
                                      + std::to_string(std::abs(turned) * 2) + "%"
                                      + (turned > 0 ? "+" : "-");
            static_cast<void>(std::system(command.c_str()));
        }
        if(pressed % 2 != 0) {
            static_cast<void>(std::system("wpctl set-mute @DEFAULT_AUDIO_SINK@ toggle"));
        }

        int  percent = 0;
        bool muted   = false;
        if(read(percent, muted) && (percent != shown || muted != shownMuted)) {
            shown      = percent;
            shownMuted = muted;
            link.send(Protocol::Command{
              Protocol::Gauge{.level
                              = static_cast<std::uint8_t>(std::clamp(percent, 0, 100) * 255 / 100),
                              .pixel = static_cast<std::uint8_t>(muted ? 4 : 2)}
            });
            std::printf("volume %d %%%s\n", percent, muted ? " (muted)" : "");
            std::fflush(stdout);
        }
        std::this_thread::sleep_for(turned != 0 || pressed != 0 ? 20ms : 120ms);
    }
}

// ---- the screen ------------------------------------------------------------------------------

/// The terminal's size in cells: RTXUI_HEADLESS's when it is set (the screen is that size then),
/// else the terminal's. RTXUI 0.1.4 tells no component when it changes: the app asks again.
struct Cells {
    int columns{140};
    int rows{50};

    bool operator==(Cells const&) const = default;
};

Cells terminalCells() {
    if(char const* headless = std::getenv("RTXUI_HEADLESS")) {
        Cells                  cells{};
        std::string_view const text{headless};
        auto const             x = text.find('x');
        if(x != std::string_view::npos
           && std::sscanf(headless, "%dx%d", &cells.columns, &cells.rows) == 2)
        {
            return cells;
        }
    }
    for(int const fd : {STDOUT_FILENO, STDIN_FILENO, STDERR_FILENO}) {
        winsize size{};
        if(::ioctl(fd, TIOCGWINSZ, &size) == 0 && size.ws_col != 0) {
            return {size.ws_col, size.ws_row};
        }
    }
    return {};
}

/// One row of a list, one choice of a row of choices, one button: what it says, its classes, and
/// the index its click hands back.
struct Row {
    std::string index;
    std::string text;
    std::string cls;

    bool operator==(Row const&) const = default;
};

void Fields(Row const&        r,
            rtxui::FieldSink& out) {
    out("index", r.index);
    out("text", r.text);
    out("cls", r.cls);
}

/// The panels. The number keys name the first ten (1 .. 9, then 0 for `link`), `w` and `r` the
/// last two; Tab goes round all of them in this order.
enum class Panel : std::uint8_t {
    pattern,
    palette,
    app,
    speed,
    brightness,
    autoCycle,
    knob,
    buttons,
    more,
    link,
    ramp,
    balance,
    count
};

constexpr auto panelCount = static_cast<std::size_t>(Panel::count);

/// Where each panel is on the screen, row by row: ↑ ↓ go from one to the one above or below.
constexpr std::array<std::array<Panel, 3>, 8> screenRows{
  {{Panel::pattern, Panel::palette, Panel::app},
   {Panel::speed, Panel::count, Panel::count},
   {Panel::brightness, Panel::count, Panel::count},
   {Panel::autoCycle, Panel::knob, Panel::count},
   {Panel::link, Panel::ramp, Panel::count},
   {Panel::balance, Panel::count, Panel::count},
   {Panel::buttons, Panel::count, Panel::count},
   {Panel::more, Panel::count, Panel::count}}
};

/// The rows from the top down to the three lists, as the template lays them out: the head and the
/// ring's box (three lines in a frame). The wheel finds the list under the pointer with it.
constexpr int listsTop = 1 + 5;

/// Everything but the lists' rows: the head, the ring's box, the lists' frame, six one-line boxes,
/// the white balance's five lines in a frame, the footer.
constexpr int fixedRows = 1 + 5 + 2 + (6 * 3) + 7 + 1;

/// At most this many list rows: a list's box stays under 16 rows with its frame.
constexpr std::size_t maxListRows = 13;

std::vector<std::string> const autoNames{"off", "10 s", "30 s", "2 min", "10 min"};
std::vector<std::string> const knobNames{"no acceleration", "gentle", "medium", "strong"};
std::vector<std::string> const linkNames{"independent", "palette follows pattern"};
std::vector<std::string> const rampNames{"5 ms", "10 ms", "20 ms", "40 ms", "80 ms"};

struct ButtonLook {
    std::string_view label;
    std::string_view kind;   ///< "" (an action), "go" or "danger"
};

constexpr std::array<ButtonLook, 5> knobButtonLooks{
  {{"<< turn", ""}, {"turn >>", ""}, {"click", ""}, {"double click", ""}, {"long press", ""}}
};
constexpr std::array<ButtonLook, 5> moreButtonLooks{
  {{"on", "go"},
   {"off", "danger"},
   {"keep favourite", ""},
   {"forget favourite", "danger"},
   {"refresh", ""}}
};

[[nodiscard]] std::optional<std::size_t> indexOf(std::string const& text,
                                                 std::size_t        limit) {
    std::size_t value{};
    if(std::sscanf(text.c_str(), "%zu", &value) != 1 || value >= limit) { return std::nullopt; }
    return value;
}

class RingApp : public rtxui::Component<RingApp> {
public:
    // the head
    std::string linkText  = "✘ NOT CONNECTED";
    std::string linkClass = "bad";
    std::string whereText;
    std::string stateText  = "no state yet";
    std::string stateClass = "chip none";
    std::string maText;

    // the ring's box
    std::string missingText;
    std::string appName;
    std::string appText;
    std::string lampText;
    std::string favouriteText;
    std::string editText;

    // the panels
    std::vector<Row>                    patternRows;
    std::vector<Row>                    paletteRows;
    std::vector<Row>                    appRows;
    std::string                         patternBar;
    std::string                         paletteBar;
    std::string                         appBar;
    std::string                         listStyle;
    std::vector<Row>                    autoRows;
    std::vector<Row>                    knobRows;
    std::vector<Row>                    linkRows;
    std::vector<Row>                    rampRows;
    std::vector<Row>                    knobButtons;
    std::vector<Row>                    moreButtons;
    std::string                         balanceTitle;
    std::array<std::string, 5>          balanceClass{};
    int                                 sliderWidth  = 40;
    int                                 balanceWidth = 40;
    std::array<std::string, panelCount> legend{};

    std::string_view view = R"html(
      <div class="app">
        <div class="head">
          <span class="title">rgb_rotary</span>
          <span class="{linkClass}"> · {linkText}</span>
          <div class="hint"> · {whereText}</div>
          <span class="fill"></span>
          <span class="{stateClass}">{stateText}</span>
          <span class="ma">{maText}</span>
        </div>

        <div class="box">
          <div class="frame now">
            <if condition="{haveState}">
              <div class="line"><span class="k">showing</span><span class="strong">{appName}</span><span>   {appText}</span></div>
              <div class="line"><span class="k">lamp</span><span>{lampText}</span><span class="dim">{favouriteText}</span></div>
              <div class="line"><span class="k">knob now</span><span>edits {editText}</span></div>
            </if>
            <else>
              <div class="line dim">{missingText}</div>
            </else>
          </div>
          <span class="legend">the ring</span>
        </div>

        <div class="grid3">
          <div class="box">
            <div class="frame list" style="{listStyle}">
              <div class="rows"><for each="{patternRows}" as="row"><div class="row {row.cls}" onclick="pickPattern({row.index})">{row.text}</div></for></div>
              <span class="bar">{patternBar}</span>
            </div>
            <span class="{legendPattern}">1 pattern</span>
          </div>
          <div class="box">
            <div class="frame list" style="{listStyle}">
              <div class="rows"><for each="{paletteRows}" as="row"><div class="row {row.cls}" onclick="pickPalette({row.index})">{row.text}</div></for></div>
              <span class="bar">{paletteBar}</span>
            </div>
            <span class="{legendPalette}">2 palette</span>
          </div>
          <div class="box">
            <div class="frame list" style="{listStyle}">
              <div class="rows"><for each="{appRows}" as="row"><div class="row {row.cls}" onclick="pickApp({row.index})">{row.text}</div></for></div>
              <span class="bar">{appBar}</span>
            </div>
            <span class="{legendApp}">3 app</span>
          </div>
        </div>

        <div class="box">
          <div class="frame"><slider class="slide" value="{speed}" min="-8" max="8" step="1" width="{sliderWidth}" /><span class="num">{speed}</span></div>
          <span class="{legendSpeed}">4 speed</span>
        </div>
        <div class="box">
          <div class="frame"><slider class="slide" value="{brightness}" min="0" max="15" step="1" width="{sliderWidth}" /><span class="num">{brightness}</span></div>
          <span class="{legendBrightness}">5 brightness</span>
        </div>

        <div class="grid2">
          <div class="box">
            <div class="frame"><for each="{autoRows}" as="o"><span class="{o.cls}" onclick="pickAuto({o.index})">{o.text}</span></for></div>
            <span class="{legendAuto}">6 auto cycle</span>
          </div>
          <div class="box">
            <div class="frame"><for each="{knobRows}" as="o"><span class="{o.cls}" onclick="pickKnob({o.index})">{o.text}</span></for></div>
            <span class="{legendKnob}">7 knob acceleration</span>
          </div>
        </div>
        <div class="grid2">
          <div class="box">
            <div class="frame"><for each="{linkRows}" as="o"><span class="{o.cls}" onclick="pickLink({o.index})">{o.text}</span></for></div>
            <span class="{legendLink}">0 pattern and palette</span>
          </div>
          <div class="box">
            <div class="frame"><for each="{rampRows}" as="o"><span class="{o.cls}" onclick="pickRamp({o.index})">{o.text}</span></for></div>
            <span class="{legendRamp}">r brightness ramp, per level</span>
          </div>
        </div>

        <div class="box">
          <div class="frame balance">
            <div class="line"><span class="{balance0Class}">red at FULL brightness (lower = less red up there)</span><slider class="slide" value="{balance0}" min="0" max="255" step="1" width="{balanceWidth}" /><span class="num">{balance0}</span></div>
            <div class="line"><span class="{balance1Class}">green when dim</span><slider class="slide" value="{balance1}" min="0" max="255" step="1" width="{balanceWidth}" /><span class="num">{balance1}</span></div>
            <div class="line"><span class="{balance2Class}">blue when dim</span><slider class="slide" value="{balance2}" min="0" max="255" step="1" width="{balanceWidth}" /><span class="num">{balance2}</span></div>
            <div class="line"><span class="{balance3Class}">green at the very BOTTOM (levels 0-1)</span><slider class="slide" value="{balance3}" min="0" max="255" step="1" width="{balanceWidth}" /><span class="num">{balance3}</span></div>
            <div class="line"><span class="{balance4Class}">blue at true FULL current (few LEDs, level 15)</span><slider class="slide" value="{balance4}" min="0" max="255" step="1" width="{balanceWidth}" /><span class="num">{balance4}</span></div>
          </div>
          <span class="{legendBalance}">{balanceTitle}</span>
        </div>

        <div class="box">
          <div class="frame"><for each="{knobButtons}" as="b"><button class="{b.cls}" onclick="knobButton({b.index})">{b.text}</button></for></div>
          <span class="{legendButtons}">8 knob and button</span>
        </div>
        <div class="box">
          <div class="frame"><for each="{moreButtons}" as="b"><button class="{b.cls}" onclick="moreButton({b.index})">{b.text}</button></for></div>
          <span class="{legendMore}">9 more</span>
        </div>

        <div class="foot">
          <span class="key">0-9</span><span> / </span><span class="key">tab</span><span> panel   </span>
          <span class="key">arrows</span><span> move   </span>
          <span class="key">enter</span><span> choose   </span>
          <span class="key">+/-</span><span> turn knob   </span>
          <span class="key">b/B</span><span> brightness   </span>
          <span class="key">c</span><span> click   </span>
          <span class="key">d</span><span> double   </span>
          <span class="key">o</span><span> long press   </span>
          <span class="key">q</span><span> quit</span>
        </div>
      </div>

      <style>
        self {
          --bg: rgb(18, 20, 25);
          --surface: rgb(24, 27, 34);
          --raised: rgb(30, 34, 43);
          --marked: rgb(44, 58, 92);
          --hover-row: rgb(60, 66, 80);
          --border: rgb(62, 70, 88);
          --bright: white;
          --text: rgb(205, 210, 218);
          --dim: rgb(110, 116, 128);
          --faint: rgb(80, 86, 98);
          --ink: rgb(16, 18, 23);
          --accent: rgb(110, 190, 230);
          --hover: rgb(235, 190, 90);
          --key: rgb(235, 190, 90);
          --action: rgb(42, 78, 124);
          --go: rgb(30, 96, 60);
          --danger: rgb(120, 36, 36);
          --ok: rgb(110, 205, 130);
          --bad: rgb(245, 95, 85);
          --ok-fill: rgb(26, 64, 42);
          --ok-text: rgb(140, 230, 160);
          display: block;
          width: 100%;
          height: 100%;
          background-color: var(--bg);
          color: var(--text);
        }
        .app { display: flex; flex-direction: column; width: 100%; height: 100%; overflow: hidden; }
        .head { display: flex; height: 1; flex-shrink: 0; padding: 0 1; white-space: pre; overflow: hidden;
                background-color: var(--surface); user-select: none; }
        .title { flex-shrink: 0; color: var(--accent); font-weight: bold; }
        .hint { flex-shrink: 100; min-width: 0; overflow: hidden; color: var(--dim); }
        .fill { flex-grow: 1; }
        .ok { flex-shrink: 0; color: var(--ok); }
        .bad { flex-shrink: 0; color: var(--bad); font-weight: bold; }
        .chip { flex-shrink: 0; padding: 0 1; font-weight: bold; }
        .chip.on { background-color: var(--ok-fill); color: var(--ok-text); }
        .chip.off { background-color: var(--raised); color: var(--dim); }
        .chip.none { color: var(--dim); font-weight: normal; }
        .ma { flex-shrink: 0; margin-left: 2; }

        .box { position: relative; flex-shrink: 0; }
        .frame { display: flex; height: 3; padding: 0 1; border: round; border-color: var(--border); overflow: hidden; }
        .legend { position: absolute; top: 0; left: 2; z-index: 1; padding: 0 1; white-space: pre; font-weight: bold;
                  background-color: var(--bg); color: var(--accent); user-select: none; }
        .legend.on { background-color: var(--accent); color: var(--ink); }
        .grid3 { display: grid; grid-template-columns: 1fr 1fr 1fr; flex-shrink: 0; }
        .grid2 { display: grid; grid-template-columns: 1fr 1fr; flex-shrink: 0; }

        .now { flex-direction: column; height: 5; }
        .line { display: flex; height: 1; white-space: pre; overflow: hidden; }
        .k { width: 9; flex-shrink: 0; color: var(--dim); }
        .strong { font-weight: bold; }
        .dim { color: var(--dim); }

        .list { padding: 0; }
        .rows { display: flex; flex-direction: column; flex-grow: 1; min-width: 0; overflow: hidden; }
        .row { height: 1; padding: 0 1; white-space: pre; overflow: hidden; user-select: none; }
        .row:hover { background-color: var(--hover-row); }
        .row.sel { background-color: var(--marked); font-weight: bold; }
        .row.sel.on { background-color: var(--accent); color: var(--ink); }
        .bar { width: 1; flex-shrink: 0; white-space: pre; color: var(--faint); }

        .slide { background-color: var(--bg); }
        .slide:hover, .slide:focus { background-color: var(--raised); }
        .slide::part(track-left) { color: var(--accent); }
        .slide::part(thumb) { color: var(--bright); }
        .slide::part(track-right) { color: var(--faint); }
        .num { flex-shrink: 0; margin-left: 1; }

        .opt { flex-shrink: 0; margin-right: 1; padding: 0 1; white-space: pre; color: var(--dim); user-select: none; }
        .opt:hover { background-color: var(--hover); color: var(--ink); }
        .opt.chosen { background-color: var(--accent); color: var(--ink); font-weight: bold; }

        .balance { flex-direction: column; height: 7; }
        .blabel { width: 52; flex-shrink: 0; color: var(--dim); }
        .blabel.cur { color: var(--ink); background-color: var(--accent); font-weight: bold; }

        .btn { flex-shrink: 0; margin-right: 1; padding: 0 1; white-space: pre; opacity: 1;
               background-color: var(--action); color: var(--bright); }
        .btn.go { background-color: var(--go); }
        .btn.danger { background-color: var(--danger); }
        .btn:hover { background-color: var(--hover); color: var(--ink); opacity: 1; }
        .btn.cur { background-color: var(--accent); color: var(--ink); font-weight: bold; opacity: 1; }

        .foot { display: flex; width: 100%; min-width: 0; height: 1; flex-shrink: 0; padding: 0 1; white-space: pre; overflow: hidden;
                color: var(--dim); background-color: var(--surface); }
        .foot span { flex-shrink: 0; }
        .key { color: var(--key); font-weight: bold; }
      </style>
    )html";

    RingApp() {
        Bind(linkText);
        Bind(linkClass);
        Bind(whereText);
        Bind(stateText);
        Bind(stateClass);
        Bind(maText);
        Bind(missingText);
        Bind(appName);
        Bind(appText);
        Bind(lampText);
        Bind(favouriteText);
        Bind(editText);
        Bind(patternRows);
        Bind(paletteRows);
        Bind(appRows);
        Bind(patternBar);
        Bind(paletteBar);
        Bind(appBar);
        Bind(listStyle);
        Bind(autoRows);
        Bind(knobRows);
        Bind(linkRows);
        Bind(rampRows);
        Bind(knobButtons);
        Bind(moreButtons);
        Bind(balanceTitle);
        Bind(sliderWidth);
        Bind(balanceWidth);
        // the model's values, two-way for the sliders: a drag writes them (Digest sends them)
        Import("haveState", model_.haveState);
        Import("speed", model_.speed);
        Import("brightness", model_.brightness);
        for(std::size_t i = 0; i < model_.balance.size(); ++i) {
            Import("balance" + std::to_string(i), model_.balance[i]);
            Import("balance" + std::to_string(i) + "Class", balanceClass[i]);
        }
        static constexpr std::array<std::string_view, panelCount> legendNames{"legendPattern",
                                                                              "legendPalette",
                                                                              "legendApp",
                                                                              "legendSpeed",
                                                                              "legendBrightness",
                                                                              "legendAuto",
                                                                              "legendKnob",
                                                                              "legendButtons",
                                                                              "legendMore",
                                                                              "legendLink",
                                                                              "legendRamp",
                                                                              "legendBalance"};
        for(std::size_t i = 0; i < panelCount; ++i) {
            Import(std::string{legendNames[i]}, legend[i]);
        }
        Bind(pickPattern);
        Bind(pickPalette);
        Bind(pickApp);
        Bind(pickAuto);
        Bind(pickKnob);
        Bind(pickLink);
        Bind(pickRamp);
        Bind(knobButton);
        Bind(moreButton);
        cells_ = terminalCells();
        rebuild();
    }

    RingApp(RingApp const&)            = delete;
    RingApp& operator=(RingApp const&) = delete;

    /// The link first: its thread hands reports to the inbox until it has stopped.
    ~RingApp() override { link_.reset(); }

    /// Starts the link. Its reports and changes land in an inbox, which a task posted to the UI
    /// thread drains (`drain()`; --render calls it itself: a HeadlessScreen runs posted tasks only
    /// while it has input). `followTerminal`: the terminal's size is asked for again and again.
    void connect(std::string    host,
                 std::string    port,
                 std::FILE*     trace,
                 rtxui::Screen* screen,
                 bool           followTerminal = true) {
        whereText = (host.empty()                          ? std::string{"duplex.0.sock"}
                     : host.find('/') != std::string::npos ? host
                                                           : host + ":" + port);
        trace_    = trace;
        screen_   = screen;
        link_     = std::make_unique<Link>(
          std::move(host),
          std::move(port),
          [this](Protocol::Report const& report) {
              if(auto const* st = std::get_if<Protocol::State>(&report);
                 st != nullptr && trace_ != nullptr)
              {
                  std::fprintf(trace_,
                               "state auto=%u knob=%u pattern=%u mA=%u\n",
                               st->autoLevel,
                               st->knob,
                               st->pattern,
                               st->milliamps);
                  std::fflush(trace_);
              }
              deliver(report);
          },
          [this] { deliver(std::nullopt); });
        rebuild();
        if(followTerminal) { tick(); }
    }

    /// What the link has handed over since the last call, applied in order; on the UI thread.
    void drain() {
        std::vector<std::optional<Protocol::Report>> got;
        {
            std::scoped_lock const lock{inboxMutex_};
            got.swap(inbox_);
        }
        for(auto const& report : got) {
            if(report) {
                std::visit([&](auto const& r) { model_.take(r); }, *report);
            }
        }
        rebuild();
    }

    [[nodiscard]] bool connected() const { return link_ && link_->connected(); }

    /// The screen's size, for --render (which has no terminal).
    void resize(Cells cells) {
        cells_ = cells;
        rebuild();
    }

    bool OnEvent(rtxui::Event event) override {
        if(auto const size = event.get_if<rtxui::Event::Resized>()) {
            cells_ = {size->width(), size->height()};
            rebuild();
            return Component<RingApp>::OnEvent(event);
        }
        if(auto const mouse = event.get_if<rtxui::Event::Mouse>()) {
            return wheel(*mouse) || Component<RingApp>::OnEvent(event);
        }
        auto const key = event.get_if<rtxui::Event::Keyboard>();
        if(!key || key->motion() == rtxui::Event::Keyboard::Released) {
            return Component<RingApp>::OnEvent(event);
        }
        // Ctrl+C is 'c' with ctrl: the screen's own, it quits
        if(key->modifier().ctrl() || key->modifier().alt()) {
            return Component<RingApp>::OnEvent(event);
        }
        if(keyboard(*key)) {
            rebuild();
            return true;
        }
        return Component<RingApp>::OnEvent(event);
    }

    // ---- what a click or a drag does --------------------------------------------------------

    void pickPattern(std::string index) { pick(Panel::pattern, index); }

    void pickPalette(std::string index) { pick(Panel::palette, index); }

    void pickApp(std::string index) { pick(Panel::app, index); }

    void pickAuto(std::string index) { pick(Panel::autoCycle, index); }

    void pickKnob(std::string index) { pick(Panel::knob, index); }

    void pickLink(std::string index) { pick(Panel::link, index); }

    void pickRamp(std::string index) { pick(Panel::ramp, index); }

    void knobButton(std::string index) { clicked(Panel::buttons, index); }

    void moreButton(std::string index) { clicked(Panel::more, index); }

    /// A drag on a slider. RTXUI 0.1.4 runs no `onchange` of a slider inside a <div> (it asks only
    /// the div's component), but what the slider writes through its binding is seen here, after
    /// the press, every move and the release: each value that differs from what the screen last
    /// showed is the user's doing, and is sent.
    bool Digest() override {
        auto const now = sliderValues();
        if(now != sliderSeen_) {
            for(std::size_t i = 0; i < now.size(); ++i) {
                if(now[i] == sliderSeen_[i]) { continue; }
                if(i >= 2) { balanceRow_ = i - 2; }
                panel_ = i == 0 ? Panel::speed : i == 1 ? Panel::brightness : Panel::balance;
                set(sliderFields[i], now[i]);
            }
            rebuild();
        }
        return Component<RingApp>::Digest();
    }

private:
    /// From the link's thread: a report, or nothing for "the link went up or down".
    void deliver(std::optional<Protocol::Report> report) {
        {
            std::scoped_lock const lock{inboxMutex_};
            inbox_.push_back(std::move(report));
        }
        rtxui::PostTask([this] { drain(); });
    }

    /// A value a panel sets: where the model keeps it, its range, the field it is sent as.
    struct Setting {
        int*            value;
        int             min;
        int             max;
        Protocol::Field field;
    };

    /// The sliders' fields: speed, brightness, the white balance's five.
    static constexpr std::array<Protocol::Field, 7> sliderFields{Protocol::Field::speed,
                                                                 Protocol::Field::brightness,
                                                                 Protocol::Field::balanceRed,
                                                                 Protocol::Field::balanceGreen,
                                                                 Protocol::Field::balanceBlue,
                                                                 Protocol::Field::balanceGreenFloor,
                                                                 Protocol::Field::balanceBlueFull};

    [[nodiscard]] std::array<int,
                             7>
    sliderValues() const {
        auto const& b = model_.balance;
        return {model_.speed, model_.brightness, b[0], b[1], b[2], b[3], b[4]};
    }

    [[nodiscard]] static int last(std::vector<std::string> const& names) {
        return std::max(0, static_cast<int>(names.size()) - 1);
    }

    [[nodiscard]] std::optional<Setting> setting(Panel panel) {
        using F = Protocol::Field;
        switch(panel) {
        case Panel::pattern: return Setting{&model_.pattern, 0, last(model_.patterns), F::pattern};
        case Panel::palette: return Setting{&model_.palette, 0, last(model_.palettes), F::palette};
        case Panel::app:     return Setting{&model_.app, 0, last(model_.apps), F::app};
        case Panel::speed:   return Setting{&model_.speed, -8, 8, F::speed};
        case Panel::brightness: return Setting{&model_.brightness, 0, 15, F::brightness};
        case Panel::autoCycle:  return Setting{&model_.autoLevel, 0, last(autoNames), F::autoCycle};
        case Panel::knob:       return Setting{&model_.knob, 0, last(knobNames), F::knob};
        case Panel::link:       return Setting{&model_.link, 0, last(linkNames), F::link};
        case Panel::ramp:       return Setting{&model_.ramp, 0, last(rampNames), F::ramp};
        case Panel::balance:
            return Setting{
              &model_.balance[balanceRow_],
              0,
              255,
              static_cast<F>(static_cast<int>(F::balanceRed) + static_cast<int>(balanceRow_))};
        default: return std::nullopt;
        }
    }

    /// Moves a panel's value by `by` and sends it at once: moving is choosing. False if it is at
    /// the end already (or the panel has none).
    bool step(Panel panel,
              int   by) {
        auto const s = setting(panel);
        if(!s) { return false; }
        auto const next = std::clamp(*s->value + by, s->min, s->max);
        if(next == *s->value) { return false; }
        *s->value = next;
        set(s->field, next);
        return true;
    }

    void pick(Panel              panel,
              std::string const& index) {
        auto const s = setting(panel);
        auto const i = indexOf(index, static_cast<std::size_t>(s ? s->max + 1 : 0));
        if(!s || !i) { return; }
        panel_    = panel;
        *s->value = static_cast<int>(*i);
        set(s->field, *s->value);
        rebuild();
    }

    void clicked(Panel              panel,
                 std::string const& index) {
        if(auto const i = indexOf(index, knobButtonLooks.size())) {
            panel_                                                = panel;
            (panel == Panel::buttons ? knobCursor_ : moreCursor_) = *i;
            press(panel, *i);
            rebuild();
        }
    }

    /// What button `i` of the row `panel` does.
    void press(Panel       panel,
               std::size_t i) {
        if(panel == Panel::buttons) {
            switch(i) {
            case 0:  turn(-1, false); break;
            case 1:  turn(1, false); break;
            case 2:  press(Protocol::Button::click); break;
            case 3:  press(Protocol::Button::doubleClick); break;
            default: press(Protocol::Button::longPress); break;
            }
            return;
        }
        switch(i) {
        case 0:  set(Protocol::Field::on, 1); break;
        case 1:  set(Protocol::Field::on, 0); break;
        case 2:  set(Protocol::Field::favourite, 1); break;
        case 3:  set(Protocol::Field::favourite, 0); break;
        default: send(Protocol::Command{Protocol::Get{.names = true}}); break;
        }
    }

    // ---- what goes to the ring --------------------------------------------------------------

    void send(Protocol::Command const& command) {
        if(link_) { link_->send(command); }
    }

    void set(Protocol::Field field,
             int             value) {
        if(trace_ != nullptr) {
            std::fprintf(trace_, "set field=%d value=%d\n", static_cast<int>(field), value);
            std::fflush(trace_);
        }
        send(Protocol::Command{
          Protocol::Set{.field = field, .value = value}
        });
    }

    void press(Protocol::Button button) {
        send(Protocol::Command{Protocol::Press{.button = button}});
    }

    void turn(int  steps,
              bool held) {
        send(Protocol::Command{
          Protocol::Turn{.steps = steps, .held = held}
        });
    }

    // ---- keys and the wheel -----------------------------------------------------------------

    /// The panel above (`by` -1) or below (+1) the given one, in the same column where it can be.
    [[nodiscard]] static std::optional<Panel> beside(Panel panel,
                                                     int   by) {
        for(std::size_t row = 0; row < screenRows.size(); ++row) {
            for(std::size_t column = 0; column < 3; ++column) {
                if(screenRows[row][column] != panel) { continue; }
                auto const next = static_cast<int>(row) + by;
                if(next < 0 || next >= static_cast<int>(screenRows.size())) { return std::nullopt; }
                auto const& to = screenRows[static_cast<std::size_t>(next)];
                for(auto c = static_cast<int>(column); c >= 0; --c) {
                    if(to[static_cast<std::size_t>(c)] != Panel::count) {
                        return to[static_cast<std::size_t>(c)];
                    }
                }
            }
        }
        return std::nullopt;
    }

    void go(int by) {
        if(auto const next = beside(panel_, by)) {
            if(*next == Panel::balance) { balanceRow_ = by > 0 ? 0 : model_.balance.size() - 1; }
            panel_ = *next;
        }
    }

    [[nodiscard]] bool isList() const { return panel_ <= Panel::app; }

    [[nodiscard]] bool isButtons() const {
        return panel_ == Panel::buttons || panel_ == Panel::more;
    }

    /// The keys, wherever the focus is. True: taken.
    bool keyboard(rtxui::Event::Keyboard const& key) {
        using K               = rtxui::Event::Keyboard;
        auto const panelIndex = static_cast<std::size_t>(panel_);
        switch(key.special()) {
        case K::Tab: panel_ = static_cast<Panel>((panelIndex + 1) % panelCount); return true;
        case K::TabReverse:
            panel_ = static_cast<Panel>((panelIndex + panelCount - 1) % panelCount);
            return true;
        case K::ArrowUp:
            if(isList()) {
                step(panel_, -1);
            } else if(panel_ == Panel::balance && balanceRow_ > 0) {
                --balanceRow_;
            } else {
                go(-1);
            }
            return true;
        case K::ArrowDown:
            if(isList()) {
                if(!step(panel_, 1)) { go(1); }
            } else if(panel_ == Panel::balance && balanceRow_ + 1 < model_.balance.size()) {
                ++balanceRow_;
            } else {
                go(1);
            }
            return true;
        case K::ArrowLeft:
        case K::ArrowRight:
            {
                auto const by = key.special() == K::ArrowLeft ? -1 : 1;
                if(isList()) {
                    // the three lists side by side: the one beside
                    auto const next = static_cast<int>(panelIndex) + by;
                    if(next >= 0 && next <= static_cast<int>(Panel::app)) {
                        panel_ = static_cast<Panel>(next);
                    }
                } else if(isButtons()) {
                    auto& cursor = panel_ == Panel::buttons ? knobCursor_ : moreCursor_;
                    cursor       = static_cast<std::size_t>(
                      std::clamp(static_cast<int>(cursor) + by,
                                 0,
                                 static_cast<int>(knobButtonLooks.size()) - 1));
                } else {
                    step(panel_, by);
                }
                return true;
            }
        case K::Return:
            // a button row presses the marked button; elsewhere moving has chosen already
            if(isButtons()) { press(panel_, panel_ == Panel::buttons ? knobCursor_ : moreCursor_); }
            return true;
        case K::Escape: return true;   // not a quit (the screen's own would be)
        default:        break;
        }

        auto const cp = key.codepoint();
        if(cp >= '0' && cp <= '9') {
            // 1 .. 9 are the first nine, 0 the tenth
            panel_ = static_cast<Panel>((cp - '0' + 9) % 10);
            return true;
        }
        switch(cp) {
        case 'w': panel_ = Panel::balance; return true;
        case 'r': panel_ = Panel::ramp; return true;
        // the brightness level, from anywhere: the white balance panel edits the level that is set
        case ']':
        case '[':
            set(Protocol::Field::brightness,
                std::clamp(model_.brightness + (cp == ']' ? 1 : -1), 0, 15));
            return true;
        case 'q':
            if(screen_ != nullptr) { screen_->Exit(); }
            return true;
        case '+': turn(1, false); return true;
        case '-': turn(-1, false); return true;
        case 'B': turn(1, true); return true;
        case 'b': turn(-1, true); return true;
        case 'c': press(Protocol::Button::click); return true;
        case 'd': press(Protocol::Button::doubleClick); return true;
        case 'o': press(Protocol::Button::longPress); return true;
        case ' ': return true;   // the screen's own would press the button a click focused
        default:  return false;
        }
    }

    /// The wheel moves the list under the pointer, and only that one, and sends it.
    bool wheel(rtxui::Event::Mouse const& mouse) {
        using M = rtxui::Event::Mouse;
        if(mouse.button() != M::WheelUp && mouse.button() != M::WheelDown) { return false; }
        auto const y = mouse.y() - 1;   // 1-based
        auto const x = mouse.x() - 1;
        if(y < listsTop || y >= listsTop + static_cast<int>(listRows_) + 2 || x < 0
           || cells_.columns <= 0)
        {
            return true;
        }
        auto const list = std::clamp(x * 3 / cells_.columns, 0, 2);
        step(static_cast<Panel>(list), mouse.button() == M::WheelUp ? -1 : 1);
        rebuild();
        return true;
    }

    /// Four times a second: the terminal's size, which RTXUI 0.1.4 does not report.
    void tick() {
        if(auto const now = terminalCells(); now != cells_) {
            cells_ = now;
            rebuild();
        }
        rtxui::PostDelayedTask([this] { tick(); }, 250ms);
    }

    // ---- the view ---------------------------------------------------------------------------

    /// A list's rows as its box shows them: `listRows_` from `top`, which keeps the chosen one in
    /// view, and a scrollbar while they do not all fit.
    void listView(Panel                           panel,
                  std::vector<std::string> const& names,
                  int                             chosen,
                  std::size_t&                    top,
                  std::vector<Row>&               rows,
                  std::string&                    bar) const {
        auto const shown = listRows_;
        auto const size  = names.size();
        if(chosen >= 0 && static_cast<std::size_t>(chosen) < size) {
            auto const c = static_cast<std::size_t>(chosen);
            if(c < top) { top = c; }
            if(c >= top + shown) { top = c + 1 - shown; }
        }
        top = std::min(top, size > shown ? size - shown : 0);
        rows.clear();
        for(std::size_t i = top; i < size && i < top + shown; ++i) {
            auto cls = std::string{static_cast<int>(i) == chosen ? "sel" : ""};
            if(static_cast<int>(i) == chosen && panel_ == panel) { cls += " on"; }
            rows.push_back(
              Row{.index = std::to_string(i), .text = names[i], .cls = std::move(cls)});
        }
        bar.clear();
        if(size > shown) {
            auto const thumb = std::max<std::size_t>(1, shown * shown / size);
            auto const at    = std::min(shown - thumb, top * shown / size);
            for(std::size_t r = 0; r < shown; ++r) {
                bar += r >= at && r < at + thumb ? "┃" : "│";
                if(r + 1 < shown) { bar += '\n'; }
            }
        }
    }

    static void choices(std::vector<std::string> const& names,
                        int                             chosen,
                        std::vector<Row>&               rows) {
        rows.clear();
        for(std::size_t i = 0; i < names.size(); ++i) {
            bool const on = static_cast<int>(i) == chosen;
            rows.push_back(Row{.index = std::to_string(i),
                               .text  = (on ? "◉ " : "○ ") + names[i],
                               .cls   = on ? "opt chosen" : "opt"});
        }
    }

    void buttons(Panel                panel,
                 std::array<ButtonLook,
                            5> const& looks,
                 std::size_t          cursor,
                 std::vector<Row>&    rows) const {
        rows.clear();
        for(std::size_t i = 0; i < looks.size(); ++i) {
            auto cls = std::string{"btn"};
            if(!looks[i].kind.empty()) { cls += " " + std::string{looks[i].kind}; }
            if(panel_ == panel && i == cursor) { cls += " cur"; }
            rows.push_back(Row{.index = std::to_string(i),
                               .text  = std::string{looks[i].label},
                               .cls   = std::move(cls)});
        }
    }

    void rebuild() {
        auto const& s         = model_.ring;
        bool const  connected = link_ && link_->connected();
        auto const  name      = [](std::vector<std::string> const& list, std::size_t i) {
            return i < list.size() ? list[i] : std::string{"?"};
        };

        linkText   = connected ? "✔ connected" : "✘ NOT CONNECTED";
        linkClass  = connected ? "ok" : "bad";
        stateText  = !model_.haveState ? "no state yet" : s.on ? "ON" : "OFF";
        stateClass = !model_.haveState ? "chip none" : s.on ? "chip on" : "chip off";
        maText     = model_.haveState ? std::to_string(s.milliamps) + " mA" : std::string{};

        missingText   = connected ? "connected, waiting for the ring's State ..."
                                  : "no ring: not connected to " + whereText
                                      + " - is `just log` running (and no other tui on it)?";
        appName       = name(model_.apps, s.app);
        appText       = appLine(model_);
        lampText      = name(model_.patterns, s.pattern) + " / " + name(model_.palettes, s.palette);
        favouriteText = s.favouriteSet ? "   (favourite kept)" : "";
        editText      = name(model_.edits, s.edit);

        // the lists take what the screen leaves, at most maxListRows, at least three
        auto const longest
          = std::max({model_.patterns.size(), model_.palettes.size(), model_.apps.size()});
        auto const room = std::max(3, cells_.rows - fixedRows);
        listRows_       = std::clamp<std::size_t>(std::min(longest, maxListRows),
                                                  1,
                                                  static_cast<std::size_t>(room));
        listStyle       = "height: " + std::to_string(listRows_ + 2) + ";";
        listView(Panel::pattern,
                 model_.patterns,
                 model_.pattern,
                 patternTop_,
                 patternRows,
                 patternBar);
        listView(Panel::palette,
                 model_.palettes,
                 model_.palette,
                 paletteTop_,
                 paletteRows,
                 paletteBar);
        listView(Panel::app, model_.apps, model_.app, appTop_, appRows, appBar);

        choices(autoNames, model_.autoLevel, autoRows);
        choices(knobNames, model_.knob, knobRows);
        choices(linkNames, model_.link, linkRows);
        choices(rampNames, model_.ramp, rampRows);
        buttons(Panel::buttons, knobButtonLooks, knobCursor_, knobButtons);
        buttons(Panel::more, moreButtonLooks, moreCursor_, moreButtons);

        // a slider takes the box's width: its frame and padding (4), its own padding (2), the number
        sliderWidth  = std::max(10, cells_.columns - 4 - 2 - 5);
        balanceWidth = std::max(10, cells_.columns - 4 - 52 - 2 - 5);
        balanceTitle
          = "w white balance   (up/down: which, left/right: value, [ and ]: brightness level "
          + std::to_string(model_.brightness) + ")";
        for(std::size_t i = 0; i < balanceClass.size(); ++i) {
            balanceClass[i]
              = panel_ == Panel::balance && i == balanceRow_ ? "blabel cur" : "blabel";
        }
        for(std::size_t i = 0; i < panelCount; ++i) {
            legend[i] = static_cast<Panel>(i) == panel_ ? "legend on" : "legend";
        }
        sliderSeen_ = sliderValues();
    }

    Model                 model_;
    std::unique_ptr<Link> link_;
    std::FILE*            trace_{};
    rtxui::Screen*        screen_{};
    Cells                 cells_{};
    Panel                 panel_{Panel::pattern};
    std::size_t           listRows_{maxListRows};
    std::size_t           patternTop_{};
    std::size_t           paletteTop_{};
    std::size_t           appTop_{};
    std::size_t           balanceRow_{};
    std::size_t           knobCursor_{};
    std::size_t           moreCursor_{};
    std::array<int, 7>    sliderSeen_{};   ///< the sliders' values as the screen last showed them
    std::mutex            inboxMutex_;
    std::vector<std::optional<Protocol::Report>> inbox_;   ///< nullopt: the link went up or down
};

/// `keys=` text as bytes: \r \n \t \e and \xHH, the rest as typed.
std::string unescape(std::string_view text) {
    std::string bytes;
    for(std::size_t i = 0; i < text.size(); ++i) {
        if(text[i] != '\\' || i + 1 == text.size()) {
            bytes += text[i];
            continue;
        }
        switch(char const c = text[++i]) {
        case 'r': bytes += '\r'; break;
        case 'n': bytes += '\n'; break;
        case 't': bytes += '\t'; break;
        case 'e': bytes += '\x1b'; break;
        case 'x':
            if(i + 2 < text.size() && std::isxdigit(static_cast<unsigned char>(text[i + 1])) != 0
               && std::isxdigit(static_cast<unsigned char>(text[i + 2])) != 0)
            {
                bytes
                  += static_cast<char>(std::stoi(std::string{text.substr(i + 1, 2)}, nullptr, 16));
                i += 2;
            } else {
                bytes += "\\x";
            }
            break;
        default: bytes += c; break;
        }
    }
    return bytes;
}

/// Where `text` starts on the screen: column (in code points) and row, 0-based.
std::optional<std::pair<int,
                        int>>
cellOf(std::string const& screen,
       std::string const& text) {
    int row = 0;
    for(std::size_t start = 0; start <= screen.size(); ++row) {
        auto const end  = std::min(screen.find('\n', start), screen.size());
        auto const line = std::string_view{screen}.substr(start, end - start);
        if(auto const at = line.find(text); at != std::string_view::npos) {
            int column = 0;
            for(std::size_t b = 0; b < at; ++b) {
                if((static_cast<unsigned char>(line[b]) & 0xC0U) != 0x80U) { ++column; }
            }
            return std::pair{column, row};
        }
        start = end + 1;
    }
    return std::nullopt;
}

/// Whether a line of the screen matches.
bool shows(std::string const& screen,
           std::regex const&  pattern) {
    for(std::size_t start = 0; start <= screen.size();) {
        auto const end = std::min(screen.find('\n', start), screen.size());
        if(std::regex_search(screen.begin() + static_cast<std::ptrdiff_t>(start),
                             screen.begin() + static_cast<std::ptrdiff_t>(end),
                             pattern))
        {
            return true;
        }
        start = end + 1;
    }
    return false;
}

/// `--render [socket=PATH] [WxH] [until=REGEX | keys=TEXT | click=TEXT ...]`: the screen, headless
/// (an RTXUI HeadlessScreen against the live link), after the steps in the order given - for the
/// end-to-end test and for a look without a terminal. `until=` waits until a line of the screen
/// matches; `keys=` types into it (unescape: `keys='2\e[B'`, mouse reports too: `keys='\e[<65;10;15M'`);
/// `click=` clicks where that text starts on the screen. No time limit: the caller says what it
/// waits for. Exit 1 if it never connected (in two seconds without until=; the screen is printed
/// all the same), 2 for a bad argument, 3 when a click= text is not on the screen.
int render(int    argc,
           char** argv) {
    struct Step {
        enum class Kind { until, keys, click };
        Kind                      kind;
        std::string               text;
        std::optional<std::regex> pattern;
    };

    std::string       socket;
    Cells             cells{140, 50};
    std::vector<Step> steps;
    for(int i = 2; i < argc; ++i) {
        std::string_view const arg{argv[i]};
        if(arg.starts_with("socket=")) {
            socket = arg.substr(7);
            if(!socket.contains('/')) { socket = "./" + socket; }   // a path, never a host
        } else if(arg.starts_with("until=")) {
            auto p = pattern(arg.substr(6));
            if(!p) { return 2; }
            steps.push_back({Step::Kind::until, std::string{arg.substr(6)}, std::move(p)});
        } else if(arg.starts_with("keys=")) {
            steps.push_back({Step::Kind::keys, unescape(arg.substr(5)), std::nullopt});
        } else if(arg.starts_with("click=") && arg.size() > 6) {
            steps.push_back({Step::Kind::click, std::string{arg.substr(6)}, std::nullopt});
        } else if(std::sscanf(argv[i], "%dx%d", &cells.columns, &cells.rows) != 2) {
            std::fprintf(stderr,
                         "unknown: %s (socket=PATH, WxH, until=REGEX, keys=TEXT, click=TEXT)\n",
                         argv[i]);
            return 2;
        }
    }
    bool const waits
      = std::ranges::any_of(steps, [](Step const& s) { return s.kind == Step::Kind::until; });

    auto app = rtxui::Ref<RingApp>::New();
    app->resize(cells);
    rtxui::HeadlessScreen screen{app, cells.columns, cells.rows};
    app->connect(socket, "34600", nullptr, nullptr, false);
    for(auto const end = std::chrono::steady_clock::now() + 2s;
        !app->connected() && (waits || std::chrono::steady_clock::now() < end);)
    {
        std::this_thread::sleep_for(20ms);
    }
    bool const open  = app->connected();
    auto const frame = [&] {
        app->drain();
        screen.Input("");
        return screen.Text();
    };
    if(!open) { steps.clear(); }   // nothing to wait for or send to: the screen as it is
    for(auto const& step : steps) {
        switch(step.kind) {
        case Step::Kind::until:
            while(!shows(frame(), *step.pattern)) { std::this_thread::sleep_for(20ms); }
            break;
        case Step::Kind::keys:
            frame();
            screen.Input(step.text);
            break;
        case Step::Kind::click:
            {
                auto const text = frame();
                auto const at   = cellOf(text, step.text);
                if(!at) {
                    std::printf("%s\n", text.c_str());
                    std::fprintf(stderr, "click=%s: not on the screen\n", step.text.c_str());
                    return 3;
                }
                screen.Click(at->first, at->second);
                break;
            }
        }
    }
    std::printf("%s\n", frame().c_str());
    return open ? 0 : 1;
}

}   // namespace

int main(int    argc,
         char** argv) {
    if(argc > 1 && std::string_view{argv[1]} == "--dump") { return dump(argc, argv); }
    if(argc > 1 && std::string_view{argv[1]} == "--volume") { return volume(); }
    if(argc > 1 && std::string_view{argv[1]} == "--render") { return render(argc, argv); }

    std::string const host = argc > 1 ? argv[1] : "";
    std::string const port = argc > 2 ? argv[2] : "34600";

    // RGB_TUI_TRACE=<file>: every Set sent and every State received, for debugging the tui
    std::FILE* const trace = std::getenv("RGB_TUI_TRACE") != nullptr
                             ? std::fopen(std::getenv("RGB_TUI_TRACE"), "w")
                             : nullptr;

    auto          app = rtxui::Ref<RingApp>::New();
    rtxui::Screen screen(app);
    screen.SetInline(false);
    app->connect(host, port, trace, &screen);
    screen.Loop();
    return 0;
}
