#pragma once
#include "ApplicationConfig.hpp"
//

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <utility>

/// The ring as the patterns see it: 31 positions, numbered the way they sit on the board, and a
/// frame of three select blocks to draw them into.
namespace Ring {

inline constexpr std::size_t chips = 3;

/// One LED's colour, as a choice among the eight corners of the palette's box (Palette.hpp): bit
/// 2, 1, 0 say that red, green, blue take slot 0. With slot 0 the bright one, mixing two pixels
/// is an OR of their bits - a red hand crossing a blue one is a magenta LED, for nothing.
enum class Pixel : std::uint8_t {
    base    = 0b000,   ///< every channel from slot 1: black in a palette whose slot 1 is black
    blue    = 0b001,
    green   = 0b010,
    cyan    = 0b011,
    red     = 0b100,
    magenta = 0b101,
    yellow  = 0b110,
    white   = 0b111,
};

[[nodiscard]] constexpr Pixel operator|(Pixel a,
                                        Pixel b) {
    return static_cast<Pixel>(std::to_underlying(a) | std::to_underlying(b));
}

/// The six saturated corners in hue order, for anything that walks round the colour wheel.
inline constexpr std::array hueOrder{Pixel::red,
                                     Pixel::yellow,
                                     Pixel::green,
                                     Pixel::cyan,
                                     Pixel::blue,
                                     Pixel::magenta};

/// A select nibble's slot bit is set for slot 1 (ISELA12, RGBA1_SEL: "1XX = selects
/// IRED_SET1"), so a Pixel bit is the inverse of it.
[[nodiscard]] constexpr Ktd::Channels channels(Pixel p) {
    auto const bits = std::to_underlying(p);
    return {.on    = true,
            .red   = (bits & 0b100U) == 0,
            .green = (bits & 0b010U) == 0,
            .blue  = (bits & 0b001U) == 0};
}

/// A ring position: which of the three drivers, and which of its twelve modules.
struct Position {
    std::uint8_t chip{};
    Ktd::Module  module{};

    [[nodiscard]] constexpr bool operator==(Position const&) const = default;
};

/// The wiring, clockwise. Driver 0 runs backwards from C2, driver 1 has its first four swapped
/// round and leaves B4 unused, driver 2 is in order.
inline constexpr std::array<Position, 31> wiring{
  {{0, Ktd::Module::c2}, {0, Ktd::Module::c1}, {0, Ktd::Module::b4}, {0, Ktd::Module::b3},
   {0, Ktd::Module::b2}, {0, Ktd::Module::b1}, {0, Ktd::Module::a4}, {0, Ktd::Module::a3},
   {0, Ktd::Module::a2}, {0, Ktd::Module::a1}, {1, Ktd::Module::a4}, {1, Ktd::Module::a3},
   {1, Ktd::Module::a2}, {1, Ktd::Module::a1}, {1, Ktd::Module::b1}, {1, Ktd::Module::b2},
   {1, Ktd::Module::b3}, {1, Ktd::Module::c1}, {1, Ktd::Module::c2}, {1, Ktd::Module::c3},
   {1, Ktd::Module::c4}, {2, Ktd::Module::a1}, {2, Ktd::Module::a2}, {2, Ktd::Module::a3},
   {2, Ktd::Module::a4}, {2, Ktd::Module::b1}, {2, Ktd::Module::b2}, {2, Ktd::Module::b3},
   {2, Ktd::Module::b4}, {2, Ktd::Module::c1}, {2, Ktd::Module::c2}}
};

inline constexpr std::size_t size = wiring.size();

/// What is wrong with the wiring table, or nothing.
[[nodiscard]] constexpr std::string_view wiringError() {
    for(std::size_t i = 0; i < size; ++i) {
        if(wiring[i].chip >= chips) { return "Ring::Wiring names a driver that does not exist"; }
        if(std::to_underlying(wiring[i].module) >= Ktd::leds) {
            return "Ring::Wiring names a module that does not exist";
        }
        for(std::size_t j = i + 1; j < size; ++j) {
            if(wiring[i] == wiring[j]) { return "Ring::Wiring has the same LED at two positions"; }
        }
    }
    return {};
}

static_assert(wiringError().empty(),
              wiringError());

using Frame = std::array<Ktd::Select::Value, chips>;

/// Draw `pixel` at `index`. An index off the end of the ring is not drawn, which is how a
/// pattern on a longer virtual ring gets its travelling gap.
constexpr void put(Frame&      frame,
                   std::size_t index,
                   Pixel       pixel) {
    if(index >= size) { return; }
    auto const& p = wiring[index];
    frame[p.chip] = Ktd::with(frame[p.chip], p.module, channels(pixel));
}

/// The select nibble at `index`: enable in bit 3, the three slot choices below it.
[[nodiscard]] constexpr unsigned nibble(Frame const& frame,
                                        std::size_t  index) {
    auto const& p      = wiring[index];
    auto const  module = static_cast<unsigned>(std::to_underlying(p.module));
    return (static_cast<unsigned>(frame[p.chip][module / 2U]) >> (module % 2U == 0 ? 4U : 0U))
         & 0xFU;
}

[[nodiscard]] constexpr bool lit(Frame const& frame,
                                 std::size_t  index) {
    return (nibble(frame, index) & 0x8U) != 0;
}

/// Draw `pixel` at `index`, mixed into what is already there.
constexpr void mix(Frame&      frame,
                   std::size_t index,
                   Pixel       pixel) {
    if(index >= size) { return; }
    if(lit(frame, index)) {
        // slot bits are inverted pixel bits
        pixel = pixel | static_cast<Pixel>(~nibble(frame, index) & 0x7U);
    }
    put(frame, index, pixel);
}

constexpr void fill(Frame& frame,
                    Pixel  pixel) {
    for(std::size_t i = 0; i < size; ++i) { put(frame, i, pixel); }
}

}   // namespace Ring
