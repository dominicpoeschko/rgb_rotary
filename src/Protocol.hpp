#pragma once
// Shared by the firmware (Remote.hpp) and the host (tui/): what goes over uc_log's "control"
// duplex channel. Nothing but the standard library and aglio in here, so that both sides can
// include it. The messages are aglio-serialised variants in aglio::Packager frames.

#include <aglio/packager.hpp>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <variant>

namespace Protocol {

// ---- host -> ring ------------------------------------------------------------------------

/// The knob, turned by `steps` (no acceleration is applied to it), `held`: with the button down.
struct Turn {
    std::int32_t steps{};
    bool         held{};
};

enum class Button : std::uint8_t { click, doubleClick, longPress };

struct Press {
    Button button{};
};

/// A setting, set directly. `value` is the index or level; for `on` and `favourite` 0 or 1;
/// for `app` 0 is the lamp.
enum class Field : std::uint8_t {
    pattern,
    palette,
    speed,
    brightness,
    autoCycle,
    knob,
    app,
    on,
    favourite,
    link,           ///< 1: choosing a pattern also selects the palette it was made for
    balanceRed,     ///< white balance (Palette::Balance): red's gain at full LED current, 0 .. 255
    balanceGreen,   ///< green's gain below a tenth of full current
    balanceBlue,    ///< blue's gain below a tenth of full current
    balanceGreenFloor,   ///< green's gain at the bottom brightness level
    balanceBlueFull,     ///< blue's gain at full LED current
    ramp                 ///< how fast a brightness change is walked: 0 (5 ms a level) .. 4 (80 ms)
};

struct Set {
    Field        field{};
    std::int32_t value{};
};

/// Asks for a State, and with `names` for every Name before it.
struct Get {
    bool names{};
};

/// What the ring shows while the "pc knob" app is up: `level`/255 of the ring in `pixel`
/// (Ring::Pixel: 1 blue, 2 green, 3 cyan, 4 red, 5 magenta, 6 yellow, 7 white).
struct Gauge {
    std::uint8_t level{};
    std::uint8_t pixel{2};
};

using Command = std::variant<Turn, Press, Set, Get, Gauge>;

// ---- ring -> host ------------------------------------------------------------------------

/// Sent when asked for, and whenever anything in it changes.
struct State {
    bool          on{};
    std::uint8_t  app{};
    std::uint8_t  pattern{};
    std::uint8_t  palette{};
    std::int8_t   speed{};
    std::uint8_t  brightness{};
    std::uint8_t  autoLevel{};
    std::uint8_t  knob{};
    std::uint8_t  edit{};
    bool          favouriteSet{};
    bool          link{};
    std::uint8_t  balanceRed{};
    std::uint8_t  balanceGreen{};
    std::uint8_t  balanceBlue{};
    std::uint8_t  balanceGreenFloor{};
    std::uint8_t  balanceBlueFull{};
    std::uint8_t  ramp{};
    std::uint16_t milliamps{};
    /// What the app that is up has to say: its state (an index into its own names) and a
    /// number - seconds left, seconds since twelve, level, round.
    std::uint8_t  appState{};
    std::uint32_t appValue{};

    [[nodiscard]] constexpr bool operator==(State const&) const = default;
};

enum class NameKind : std::uint8_t { pattern, palette, app, edit };

/// One entry of one of the lists the settings index into, so the host need not know them.
struct Name {
    NameKind             kind{};
    std::uint8_t         index{};
    std::uint8_t         count{};   ///< how many of this kind there are
    std::array<char, 16> text{};    ///< zero padded

    [[nodiscard]] constexpr std::string_view view() const {
        std::size_t n = 0;
        while(n < text.size() && text[n] != '\0') { ++n; }
        return {text.data(), n};
    }
};

[[nodiscard]] constexpr Name makeName(NameKind         kind,
                                      std::size_t      index,
                                      std::size_t      count,
                                      std::string_view text) {
    Name name{.kind  = kind,
              .index = static_cast<std::uint8_t>(index),
              .count = static_cast<std::uint8_t>(count)};
    for(std::size_t i = 0; i < text.size() && i < name.text.size(); ++i) { name.text[i] = text[i]; }
    return name;
}

/// The knob and the button while the "pc knob" app is up: they are the host's to act on.
struct Input {
    std::int32_t steps{};
    std::uint8_t clicks{};
};

using Report = std::variant<State, Name, Input>;

// ---- framing -------------------------------------------------------------------------------

/// CRC-16/CCITT-FALSE, in software on both sides so that they cannot disagree.
struct Crc {
    using type = std::uint16_t;

    static constexpr type calc(std::span<std::byte const> data) {
        std::uint32_t crc = 0xFFFF;
        for(auto const byte : data) {
            crc ^= static_cast<std::uint32_t>(byte) << 8U;
            for(int bit = 0; bit < 8; ++bit) {
                crc = ((crc & 0x8000U) != 0 ? (crc << 1U) ^ 0x1021U : crc << 1U) & 0xFFFFU;
            }
        }
        return static_cast<type>(crc);
    }
};

struct PackagerConfig {
    using Crc                                   = Protocol::Crc;
    using Size_t                                = std::uint8_t;
    static constexpr std::uint16_t packageStart = 0x55AA;
    static constexpr Size_t        maxSize      = 64;
};

using Packager = aglio::Packager<PackagerConfig>;

}   // namespace Protocol
