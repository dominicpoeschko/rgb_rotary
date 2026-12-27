// rgb_rotary_fake: the ring for testing rgb_rotary_tui without one - src/Protocol.hpp behind a unix
// socket, one client at a time, as uc_log_printer's duplex.0.sock serves it. Not the firmware:
// a State that takes every Set as it is (no ranges, no current budget), the Names of 24 patterns,
// 9 palettes, the 17 apps and 5 settings. A Get answers the Names (with names) and the State; every
// Set answers a State; in the "pc knob" app (15) a Turn or a click comes back as an Input, a Gauge
// sets the app's value. Every command is logged on stdout, one line each (e2e_test.sh waits for
// them).
//
//   rgb_rotary_fake <socket path>
#include "Protocol.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include <variant>
#include <vector>

namespace {

int client = -1;

void send(Protocol::Report const& report) {
    std::vector<std::byte> frame;
    if(!Protocol::Packager::pack(frame, report)) {
        std::printf("cannot pack a report\n");
        return;
    }
    static_cast<void>(::send(client, frame.data(), frame.size(), MSG_NOSIGNAL));
}

std::vector<std::string> numbered(char const* stem,
                                  int         count) {
    std::vector<std::string> names;
    for(int i = 0; i < count; ++i) { names.push_back(std::string{stem} + " " + std::to_string(i)); }
    return names;
}

constexpr std::uint8_t pcKnob = 15;

}   // namespace

int main(int    argc,
         char** argv) {
    if(argc != 2) {
        std::fprintf(stderr, "usage: rgb_rotary_fake <socket path>\n");
        return 2;
    }
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    if(std::string_view{argv[1]}.size() >= sizeof(address.sun_path)) {
        std::fprintf(stderr, "%s: longer than a unix socket path can be\n", argv[1]);
        return 2;
    }
    std::snprintf(address.sun_path, sizeof(address.sun_path), "%s", argv[1]);
    ::unlink(argv[1]);
    int const server = ::socket(AF_UNIX, SOCK_STREAM, 0);
    if(::bind(server, reinterpret_cast<sockaddr const*>(&address), sizeof(address)) != 0
       || ::listen(server, 1) != 0)
    {
        std::perror(argv[1]);
        return 1;
    }

    auto const               patterns = numbered("pattern", 24);
    auto const               palettes = numbered("palette", 9);
    std::vector<std::string> apps{"lamp",
                                  "spin",
                                  "timer",
                                  "clock",
                                  "stop the light",
                                  "simon",
                                  "colour",
                                  "wheel",
                                  "reaction",
                                  "metronome",
                                  "stopwatch",
                                  "memory",
                                  "snake",
                                  "breathe",
                                  "sleep",
                                  "pc knob",
                                  "dimmer"};
    std::vector<std::string> edits{"pattern", "palette", "speed", "brightness", "auto"};
    Protocol::State          s{.on                = true,
                               .app               = 2,
                               .pattern           = 17,
                               .palette           = 3,
                               .speed             = -3,
                               .brightness        = 9,
                               .autoLevel         = 2,
                               .knob              = 1,
                               .edit              = 3,
                               .favouriteSet      = true,
                               .link              = true,
                               .balanceRed        = 200,
                               .balanceGreen      = 180,
                               .balanceBlue       = 150,
                               .balanceGreenFloor = 120,
                               .balanceBlueFull   = 230,
                               .ramp              = 3,
                               .milliamps         = 312,
                               .appState          = 1,
                               .appValue          = 125};

    std::setvbuf(stdout, nullptr, _IOLBF, 0);
    std::printf("listening\n");
    while(true) {
        client = ::accept(server, nullptr, nullptr);
        if(client < 0) { continue; }
        std::printf("client\n");
        std::vector<std::byte>     buffer;
        std::array<std::byte, 256> chunk{};
        while(true) {
            auto const n = ::recv(client, chunk.data(), chunk.size(), 0);
            if(n <= 0) { break; }
            buffer.insert(buffer.end(), chunk.begin(), chunk.begin() + n);
            while(!buffer.empty()) {
                Protocol::Command command{};
                auto const        result = Protocol::Packager::unpack(buffer, command);
                auto const        used   = result ? result->consumed : result.error().consumed;
                buffer.erase(buffer.begin(), buffer.begin() + static_cast<std::ptrdiff_t>(used));
                if(!result) {
                    if(used == 0) { break; }
                    continue;
                }
                if(auto const* get = std::get_if<Protocol::Get>(&command)) {
                    std::printf("get names=%d\n", get->names);
                    if(get->names) {
                        auto const all
                          = [](Protocol::NameKind kind, std::vector<std::string> const& list) {
                                for(std::size_t i = 0; i < list.size(); ++i) {
                                    send(Protocol::makeName(kind, i, list.size(), list[i]));
                                }
                            };
                        all(Protocol::NameKind::pattern, patterns);
                        all(Protocol::NameKind::palette, palettes);
                        all(Protocol::NameKind::app, apps);
                        all(Protocol::NameKind::edit, edits);
                    }
                    send(s);
                } else if(auto const* set = std::get_if<Protocol::Set>(&command)) {
                    std::printf("set field=%d value=%d\n",
                                static_cast<int>(set->field),
                                set->value);
                    auto const v  = set->value;
                    auto const u8 = static_cast<std::uint8_t>(v);
                    using F       = Protocol::Field;
                    switch(set->field) {
                    case F::pattern:           s.pattern = u8; break;
                    case F::palette:           s.palette = u8; break;
                    case F::speed:             s.speed = static_cast<std::int8_t>(v); break;
                    case F::brightness:        s.brightness = u8; break;
                    case F::autoCycle:         s.autoLevel = u8; break;
                    case F::knob:              s.knob = u8; break;
                    case F::app:               s.app = u8; break;
                    case F::on:                s.on = v != 0; break;
                    case F::favourite:         s.favouriteSet = v != 0; break;
                    case F::link:              s.link = v != 0; break;
                    case F::balanceRed:        s.balanceRed = u8; break;
                    case F::balanceGreen:      s.balanceGreen = u8; break;
                    case F::balanceBlue:       s.balanceBlue = u8; break;
                    case F::balanceGreenFloor: s.balanceGreenFloor = u8; break;
                    case F::balanceBlueFull:   s.balanceBlueFull = u8; break;
                    case F::ramp:              s.ramp = u8; break;
                    }
                    send(s);
                } else if(auto const* turn = std::get_if<Protocol::Turn>(&command)) {
                    std::printf("turn steps=%d held=%d\n", turn->steps, turn->held);
                    if(s.app == pcKnob) { send(Protocol::Input{.steps = turn->steps}); }
                } else if(auto const* press = std::get_if<Protocol::Press>(&command)) {
                    std::printf("press button=%d\n", static_cast<int>(press->button));
                    if(s.app == pcKnob && press->button == Protocol::Button::click) {
                        send(Protocol::Input{.clicks = 1});
                    }
                } else if(auto const* gauge = std::get_if<Protocol::Gauge>(&command)) {
                    std::printf("gauge level=%u pixel=%u\n", gauge->level, gauge->pixel);
                    s.appValue = gauge->level;
                    send(s);
                }
            }
        }
        std::printf("client gone\n");
        ::close(client);
        client = -1;
    }
}
