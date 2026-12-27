#pragma once
#include "Ring.hpp"
//

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <string_view>

/// A KTD2061 holds two colours, not twelve, and every LED takes each of its red, green and blue
/// from one or the other. So what a chip can show at once is the eight corners of the box those
/// two colours span in RGB (data sheet rev 04e, "Setting an 8-Color Palette"), and a palette
/// here is that box: a pair of colours. White and black span the whole cube and give the eight
/// saturated colours; two close colours give eight shades between them.
///
/// Changing the box recolours the whole ring for six bytes a chip, and the chip cross-fades it.
namespace Palette {

struct Rgb {
    std::uint8_t r{};
    std::uint8_t g{};
    std::uint8_t b{};

    [[nodiscard]] constexpr bool operator==(Rgb const&) const = default;
};

/// A point on the colour wheel: 1536 steps a turn, red at 0, green at 512, blue at 1024.
inline constexpr std::uint32_t hueTurn = 1536;

[[nodiscard]] constexpr Rgb hue(std::uint32_t h) {
    h %= hueTurn;
    auto const up   = static_cast<std::uint8_t>(h % 256U);
    auto const down = static_cast<std::uint8_t>(255U - up);
    switch(h / 256U) {
    case 0:  return {255, up, 0};
    case 1:  return {down, 255, 0};
    case 2:  return {0, 255, up};
    case 3:  return {0, down, 255};
    case 4:  return {up, 0, 255};
    default: return {255, 0, down};
    }
}

[[nodiscard]] constexpr Rgb scaled(Rgb           c,
                                   std::uint32_t level) {
    auto const s = [&](std::uint8_t v) { return static_cast<std::uint8_t>(v * level / 255U); };
    return {s(c.r), s(c.g), s(c.b)};
}

struct Box {
    Rgb slot0{};
    Rgb slot1{};
};

/// The colour a pixel has in a box, for the host side of things: documentation, a preview, the
/// static_asserts below.
[[nodiscard]] constexpr Rgb corner(Box const&  box,
                                   Ring::Pixel pixel) {
    auto const bits = std::to_underlying(pixel);
    return {(bits & 0b100U) != 0 ? box.slot0.r : box.slot1.r,
            (bits & 0b010U) != 0 ? box.slot0.g : box.slot1.g,
            (bits & 0b001U) != 0 ? box.slot0.b : box.slot1.b};
}

struct Description {
    std::string_view name;

    /// A fixed box, or - when `wheel` is set - nothing: the box is then two points on the colour
    /// wheel, slot 0 at the turning hue and slot 1 `hueOffset` further on at `slot1Level`/255.
    Box           box{};
    bool          wheel{};
    std::uint16_t hueOffset{};
    std::uint8_t  slot1Level{};
    /// Hue steps a second; 64 is a turn in 24 s.
    std::uint16_t rate{};
    /// Added per driver, so the three thirds of the ring hold three different boxes. A colour
    /// then cannot cross from one driver's LEDs to the next, which is the point of it.
    std::uint16_t chipStep{};
    /// A fixed box for each driver instead of `box`: six colours on the ring at once (24 with
    /// the mixed corners), as long as each stays in its third.
    bool               perChip{};
    std::array<Box, 3> boxes{};
};

inline constexpr std::array all{
  Description{.name = "Spectrum", .box = {{255, 255, 255}, {0, 0, 0}}},
  Description{.name = "Pastel", .box = {{255, 255, 255}, {80, 80, 80}}},
  Description{.name = "Sunset", .box = {{255, 110, 0}, {60, 0, 140}}},
  Description{.name = "Ocean", .box = {{0, 200, 255}, {0, 20, 90}}},
  Description{.name = "Forest", .box = {{150, 255, 0}, {0, 70, 40}}},
  Description{.name = "Ember", .box = {{255, 140, 30}, {120, 10, 0}}},
  Description{.name = "Ice", .box = {{180, 230, 255}, {0, 40, 120}}},
  Description{.name = "Candy", .box = {{255, 0, 150}, {0, 200, 255}}},
  Description{.name = "Wheel", .wheel = true, .hueOffset = 512, .slot1Level = 90, .rate = 64},
  Description{.name       = "Tricolore",
              .wheel      = true,
              .hueOffset  = 768,
              .slot1Level = 60,
              .rate       = 16,
              .chipStep   = 512},
  Description{.name = "Aurora", .box = {{0, 255, 120}, {70, 0, 160}}},
  Description{.name = "Lava", .box = {{255, 70, 0}, {90, 0, 0}}},
  Description{.name = "Gold", .box = {{255, 190, 60}, {70, 25, 0}}},
  Description{.name = "Neon", .box = {{255, 0, 255}, {0, 255, 40}}},
  // two full-bright complementary hues going round the wheel: every corner is a strong colour
  Description{.name = "Duo", .wheel = true, .hueOffset = 768, .slot1Level = 255, .rate = 32},
  // spring: blossom on fresh green; summer: sun on sky; autumn: leaves on bark
  Description{.name    = "Seasons",
              .perChip = true,
              .boxes   = {{{{255, 120, 170}, {40, 160, 30}},
                           {{255, 210, 40}, {0, 90, 200}},
                           {{255, 90, 0}, {90, 30, 10}}}}},
  // a third each of red, green and blue, every one from its brightest to a deep shade
  Description{
              .name    = "Thirds",
              .perChip = true,
              .boxes
    = {{{{255, 40, 40}, {70, 0, 0}}, {{60, 255, 60}, {0, 60, 0}}, {{60, 90, 255}, {0, 0, 80}}}}},
};

enum class Id : std::uint8_t {
    spectrum,
    pastel,
    sunset,
    ocean,
    forest,
    ember,
    ice,
    candy,
    wheel,
    tricolore,
    aurora,
    lava,
    gold,
    neon,
    duo,
    seasons,
    thirds
};

static_assert(std::to_underlying(Id::thirds) + 1 == all.size());

// Sunset's corners, as the README lists them
static_assert(corner(all[2].box,
                     Ring::Pixel::white)
              == Rgb{255,
                     110,
                     0});
static_assert(corner(all[2].box,
                     Ring::Pixel::red)
              == Rgb{255,
                     0,
                     140});
static_assert(corner(all[2].box,
                     Ring::Pixel::cyan)
              == Rgb{60,
                     110,
                     0});

/// What a box turns into on a driver that reports it is hot: the same picture in reds, so the
/// warning is on the ring and costs the driver less (green and blue are most of the current).
[[nodiscard]] constexpr Box hot(Box const& b) {
    auto const tint = [](Rgb c) {
        auto const level = std::max({c.r, c.g, c.b});
        return Rgb{level, static_cast<std::uint8_t>(c.g / 6U), static_cast<std::uint8_t>(c.b / 6U)};
    };
    return {tint(b.slot0), tint(b.slot1)};
}

/// What each channel is scaled by, out of 255, before brightness and gamma.
struct Gains {
    std::uint8_t r{255};
    std::uint8_t g{255};
    std::uint8_t b{255};

    [[nodiscard]] constexpr bool operator==(Gains const&) const = default;

    [[nodiscard]] constexpr Rgb operator()(Rgb c) const {
        return {static_cast<std::uint8_t>(c.r * r / 255U),
                static_cast<std::uint8_t>(c.g * g / 255U),
                static_cast<std::uint8_t>(c.b * b / 255U)};
    }

    [[nodiscard]] constexpr Box operator()(Box const& box) const {
        return {(*this)(box.slot0), (*this)(box.slot1)};
    }
};

namespace Detail {
    /// log2 of `x` (>= 1) in 1/256, the fraction taken as linear - and its exact inverse, so
    /// that what goes in at the ends of a scale comes out again.
    [[nodiscard]] constexpr std::uint32_t log2q(std::uint32_t x) {
        auto const n = static_cast<std::uint32_t>(std::bit_width(x)) - 1U;
        return (n << 8U)
             | static_cast<std::uint32_t>((((std::uint64_t{x} << 16U) >> n) - 65536U) >> 8U);
    }

    [[nodiscard]] constexpr std::uint32_t exp2q(std::uint32_t y) {
        return static_cast<std::uint32_t>((std::uint64_t{65536U + ((y & 0xFFU) << 8U)} << (y >> 8U))
                                          >> 16U);
    }
}   // namespace Detail

/// White balance, as a function of the LED current.
///
/// Found on this ring, 2026-09-18, by setting the gains of every brightness level by eye against
/// the Spectrum palette's white: up to about a tenth of full scale the balance is flat - red
/// full, green and blue a little under - and above that red has to come down, by about 58 of 255
/// for every doubling of the current: 245 at 0.11 of full scale, 219 at 0.19, 174 at 0.26, 155
/// at 0.35. Two white LEDs alone at full current and red 155 were "still reddish", so it is the
/// current through the LED that matters and not the load on the supply: green and blue LEDs lose
/// efficiency with current faster than red ones. A line in the logarithm of the current through
/// those points comes to a red gain of about 70 at full scale.
///
/// The three numbers are what is left to set by eye (tui panel `w`): where red ends up at full
/// current, and where green and blue sit below the knee.
struct Balance {
    std::uint8_t redAtFull{70};
    std::uint8_t greenWhenDim{243};
    std::uint8_t blueWhenDim{238};
    // the two ends, from the second look: with the curve above, the bottom two levels were still
    // a little green, and two lone LEDs at true full current a little blue
    std::uint8_t greenAtFloor{232};   // 228 first; level 0 was then "a very little too red"
    std::uint8_t blueAtFull{225};

    [[nodiscard]] constexpr bool operator==(Balance const&) const = default;

    /// Below this fraction of full scale (in 1/65536) the balance is flat: a tenth.
    static constexpr std::uint32_t knee = 6554;

    /// Below this fraction green starts easing towards greenAtFloor: a sixty-fourth.
    static constexpr std::uint32_t bottom = 1024;

    /// The gains for a channel driven to `gain`/65536 of full scale.
    [[nodiscard]] constexpr Gains at(std::uint32_t gain) const {
        auto const kneeHere = Detail::log2q(knee);
        auto const full     = Detail::log2q(65536);
        auto const at = std::clamp(Detail::log2q(std::max<std::uint32_t>(gain, 1)), kneeHere, full);
        // 0 at the knee, 256 at full scale, linear in the logarithm of the current
        auto const t = (at - kneeHere) * 256U / (full - kneeHere);
        // green and blue are back at full by the middle of that
        auto const t2   = std::min<std::uint32_t>(t * 2U, 256U);
        auto const lerp = [](std::uint32_t from, std::uint32_t to, std::uint32_t by) {
            return static_cast<std::uint8_t>((from * (256U - by) + to * by) / 256U);
        };
        // the bottom: from Bottom (1/64 of full scale) down to the floor of the brightness scale
        // (1/256) green eases from greenWhenDim to greenAtFloor
        auto const low        = Detail::log2q(256);
        auto const bottomHere = Detail::log2q(bottom);
        auto const lq
          = std::clamp(Detail::log2q(std::max<std::uint32_t>(gain, 1)), low, bottomHere);
        auto const tLow = (bottomHere - lq) * 256U / (bottomHere - low);
        // the top: over the last octave blue comes down to blueAtFull
        auto const tTop = at > full - 256U ? at - (full - 256U) : 0U;

        return {lerp(255, redAtFull, t),
                lerp(lerp(greenWhenDim, 255, t2), greenAtFloor, tLow),
                lerp(lerp(blueWhenDim, 255, t2), blueAtFull, tTop)};
    }
};

// the points it was fitted to: red 155 at 0.347 of full scale, 174 at 0.257, within what an eye
// can set
static_assert(Balance{}.at(22740).r > 145 && Balance{}.at(22740).r < 165);
static_assert(Balance{}.at(16843).r > 165 && Balance{}.at(16843).r < 190);
static_assert(Balance{}.at(3000)
              == Gains{255,
                       243,
                       238});
static_assert(Balance{}.at(256)
              == Gains{255,
                       232,
                       238});
static_assert(Balance{}.at(65536)
              == Gains{70,
                       255,
                       225});

[[nodiscard]] constexpr bool moves(Description const& p) { return p.wheel && p.rate != 0; }

/// The box of palette `p` on driver `chip`, `ms` after power-up.
[[nodiscard]] constexpr Box box(Description const& p,
                                std::size_t        chip,
                                std::uint32_t      ms) {
    if(p.perChip) { return p.boxes[chip % p.boxes.size()]; }
    if(!p.wheel) { return p.box; }
    auto const turned = static_cast<std::uint32_t>(std::uint64_t{ms} * p.rate / 1000U % hueTurn);
    auto const h      = turned + static_cast<std::uint32_t>(chip) * p.chipStep;
    return {hue(h), scaled(hue(h + p.hueOffset), p.slot1Level)};
}

namespace Detail {
    /// x^y for 0 < x <= 1, in a constant expression: the library's pow is not constexpr here.
    consteval double power(double x,
                           double y) {
        // ln x, with x brought into [0.5, 1] first so the series is short
        double ln = 0.0;
        while(x < 0.5) {
            x *= 2.0;
            ln -= std::numbers::ln2;
        }
        auto const z    = (x - 1.0) / (x + 1.0);
        double     term = z;
        for(int n = 1; n < 60; n += 2) {
            ln += 2.0 * term / n;
            term *= z * z;
        }
        // e^(y ln x) = 1 / e^t with t >= 0, so every term of the series is positive
        auto const t   = -y * ln;
        double     sum = 1.0;
        term           = 1.0;
        for(int n = 1; n < 80; ++n) {
            term *= t / n;
            sum += term;
        }
        return 1.0 / sum;
    }

    /// The nearest integer, halves away from zero, in a constant expression.
    template<typename I>
    consteval I nearest(double v) {
        return static_cast<I>(v + (v < 0.0 ? -0.5 : 0.5));
    }

    /// Perceived level 0..255 to LED current as a fraction of full scale in 1/65535: a gamma of
    /// 2.2, because the eye's response to current is nowhere near linear.
    inline constexpr auto linear = [] consteval {
        std::array<std::uint16_t, 256> t{};
        for(std::size_t v = 1; v < t.size(); ++v) {
            t[v] = nearest<std::uint16_t>(65535.0 * power(static_cast<double>(v) / 255.0, 2.2));
        }
        return t;
    }();

    static_assert(linear[0] == 0 && linear[255] == 65535);
    static_assert(linear[128] == 14386);   // 65535 * (128/255)^2.2
}   // namespace Detail

/// Brightness as the encoder sets it: sixteen levels, in GEOMETRIC steps - each the same factor
/// brighter than the one before, which is what reads as even steps, and which puts more of them
/// at the dim end than a power curve did.
///
/// The bottom is fixed: white at `FloorCodes` night-mode codes. Lower than that and a tint no
/// longer survives the rounding - on the ring the colours visibly changed from level to level
/// when white was 2 to 6 codes. The top is `ceiling`: all of full scale, or as much of it as
/// the supply budget leaves for the frame being shown (Ui::limit). Levels in between are
/// interpolated in the logarithm, so there are sixteen distinct steps whatever the ceiling.
///
/// Up to a sixteenth of full scale the drivers run in night mode, where every current is a
/// sixteenth (CONTROL EN_MODE 01: 0 to 1.5 mA, data sheet "Night Mode") and the 192 codes are
/// spent on the range a dim ring actually uses; above that, normal mode (0 to 24 mA).
struct Brightness {
    static constexpr std::uint8_t levels = 16;

    /// Gains are fractions of full scale in 1/65536.
    static constexpr std::uint32_t one        = 65536;
    static constexpr std::uint32_t floorCodes = 12;
    static constexpr std::uint32_t floor      = one * floorCodes / (Ktd::fullScale * 16U);   // 256

    std::uint8_t  level{5};       ///< 0 .. Levels-1
    std::uint32_t ceiling{one};   ///< what the top level comes to, Floor .. One

    /// The fraction of full scale a channel at 255 is driven to.
    [[nodiscard]] constexpr std::uint32_t gain() const {
        auto const lo = Detail::log2q(floor);
        auto const hi = Detail::log2q(std::clamp(ceiling, floor * 2U, one));
        return Detail::exp2q(lo + (hi - lo) * level / (levels - 1U));
    }

    [[nodiscard]] constexpr bool night() const { return gain() * 16U <= one; }

    [[nodiscard]] constexpr Ktd::Mode mode() const {
        return night() ? Ktd::Mode::night : Ktd::Mode::normal;
    }

    /// The current code for a channel value. A channel that is meant to be on stays on, however
    /// dim: code 1 is the floor.
    [[nodiscard]] constexpr std::uint8_t code(std::uint8_t v) const {
        if(v == 0) { return 0; }
        // gamma for the colour, the gain for the brightness: both are currents by now
        auto const linear = std::uint64_t{Detail::linear[v]} * gain() * (night() ? 16U : 1U) / one;
        auto const c      = (linear * Ktd::fullScale + 32767U) / 65535U;
        return static_cast<std::uint8_t>(std::clamp<std::uint64_t>(c, 1U, Ktd::fullScale));
    }

    [[nodiscard]] constexpr Ktd::Colour::Value slots(Box const& b) const {
        return {code(b.slot0.r),
                code(b.slot0.g),
                code(b.slot0.b),
                code(b.slot1.r),
                code(b.slot1.g),
                code(b.slot1.b)};
    }
};

static_assert(Brightness::floor == 256);
static_assert(Detail::exp2q(Detail::log2q(256)) == 256
              && Detail::exp2q(Detail::log2q(65536)) == 65536);
// the two ends: full scale at the top, white at FloorCodes night codes at the bottom
static_assert(Brightness{.level = 15}.code(255) == Ktd::fullScale);
static_assert(Brightness{.level = 0}.night()
              && Brightness{.level = 0}.code(255) == Brightness::floorCodes);
// and the bottom stays where it is when the ceiling comes down
static_assert(Brightness{.level   = 0,
                         .ceiling = Brightness::one / 3}
                .code(255)
              == Brightness::floorCodes);
// sixteen distinct steps, each brighter than the last, across the change of mode too
static_assert([] {
    for(std::uint32_t ceiling : {Brightness::one, Brightness::one / 3, Brightness::one / 10}) {
        for(std::uint8_t level = 1; level < Brightness::levels; ++level) {
            if(Brightness{.level = level, .ceiling = ceiling}.gain()
               <= Brightness{.level = static_cast<std::uint8_t>(level - 1), .ceiling = ceiling}
                    .gain())
            {
                return false;
            }
        }
    }
    return true;
}());

}   // namespace Palette
