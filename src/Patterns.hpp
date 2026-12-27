#pragma once
#include "Palette.hpp"
#include "Ring.hpp"
//

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <utility>

/// The patterns. Each is a pure function of two counters, so every one of them can be run in a
/// static_assert: `step` advances on the pattern's period, `phase` once for every frame that has
/// actually gone out on the wire (only for a pattern that asks for it).
///
/// A pattern draws pixels, not colours - which colour a pixel is belongs to the palette. The
/// two-colour patterns draw White and Base (slot 0 and slot 1 as they are), which looks right in
/// every palette; the ones that walk Ring::HueOrder want a palette with a wide box.
namespace Patterns {

using Ring::Frame;
using Ring::Pixel;

struct Ctx {
    std::uint32_t step{};
    std::uint32_t phase{};
};

struct Output {
    Frame         frame{};
    Ktd::FadeRate fade{};
};

using Fn = void (*)(Output&,
                    Ctx const&);

/// lowbias32: the patterns' only source of randomness, so that they stay functions of `step`.
[[nodiscard]] constexpr std::uint32_t hash(std::uint32_t x) {
    x ^= x >> 16U;
    x *= 0x7FEB'352DU;
    x ^= x >> 15U;
    x *= 0x846C'A68BU;
    x ^= x >> 16U;
    return x;
}

[[nodiscard]] constexpr std::uint32_t hash(std::uint32_t a,
                                           std::uint32_t b) {
    return hash(a ^ hash(b + 0x9E37'79B9U));
}

/// Six colours chasing round a virtual ring of 40: the nine positions that fall off the end of
/// the real one are not drawn, which is the gap that travels. The spacing alternates 7/6 and
/// 6/7 and every other colour hops one or two places on a three-frame cycle; at wire speed that
/// smears each colour over its neighbours instead of reading as a rotating hexagon.
constexpr void chase(Output&    out,
                     Ctx const& ctx) {
    constexpr std::uint32_t virtual_ = 40;

    auto const d       = ctx.phase % 3U;
    auto const spacing = ctx.phase / 3U;
    auto const n1      = 6U + (spacing % 2U == 0 ? 1U : 0U);
    auto const n2      = 6U + (spacing % 2U == 0 ? 0U : 1U);

    std::uint32_t at = ctx.step;
    for(std::size_t colour = 0; colour < Ring::hueOrder.size(); ++colour) {
        auto const hop = colour % 2U == 0 ? d % 2U : d;
        Ring::put(out.frame, (at + hop) % virtual_, Ring::hueOrder[colour]);
        at += colour % 2U == 0 ? n1 : n2;
    }
}

/// A head with the chip's own fade as its tail: only two LEDs are ever written, the rest of
/// the comet is current still decaying.
constexpr void comet(Output&    out,
                     Ctx const& ctx) {
    auto const head = ctx.step % Ring::size;
    Ring::put(out.frame, head, Pixel::white);
    Ring::put(out.frame, (head + Ring::size - 1) % Ring::size, Pixel::base);
}

/// The six hues as six arcs, turning.
constexpr void rainbow(Output&    out,
                       Ctx const& ctx) {
    for(std::size_t i = 0; i < Ring::size; ++i) {
        auto const at = (i + ctx.step) % Ring::size;
        Ring::put(out.frame, i, Ring::hueOrder[at * Ring::hueOrder.size() / Ring::size]);
    }
}

/// Every third LED, marching, the two colours of the palette taking turns.
constexpr void theatre(Output&    out,
                       Ctx const& ctx) {
    for(std::size_t i = 0; i < Ring::size; ++i) {
        auto const at = i + ctx.step;
        if(at % 3U == 0) {
            Ring::put(out.frame, i, (at / 3U) % 2U == 0 ? Pixel::white : Pixel::base);
        }
    }
}

/// A dim ring with a few LEDs flashing up, one of them in colour. The fade does the twinkling,
/// and the rate is part of it (data sheet, "Fade Rate": a rise reads as over in half a time
/// constant, a fall takes five): the flashes go up on a fast rate, and the step after writes
/// nothing but the dim ring, on a slow one.
constexpr void sparkle(Output&    out,
                       Ctx const& ctx) {
    Ring::fill(out.frame, Pixel::base);
    if(ctx.step % 2U != 0) {
        out.fade = Ktd::FadeRate::ms250;
        return;
    }
    out.fade = Ktd::FadeRate::ms63;
    for(std::uint32_t k = 0; k < 3; ++k) {
        Ring::put(out.frame, hash(ctx.step, k) % Ring::size, Pixel::white);
    }
    auto const h = hash(ctx.step, 3);
    Ring::put(out.frame, h % Ring::size, Ring::hueOrder[(h >> 8U) % Ring::hueOrder.size()]);
}

/// The data sheet's breathing recipe ("Fade Rate"): to the eye a rise is over in half a time
/// constant and a fall takes four to six, so breathe in on a slow rate and out on a fast one.
/// Two seconds on at 1 s, three seconds off at 500 ms; nothing else is written.
constexpr void breathe(Output&    out,
                       Ctx const& ctx) {
    if(ctx.step % 10U < 4U) {
        Ring::fill(out.frame, Pixel::white);
        out.fade = Ktd::FadeRate::ms1000;
    } else {
        out.fade = Ktd::FadeRate::ms500;
    }
}

/// All eight corners of the box as eight arcs, standing still: what moves is the palette.
constexpr void arcs(Output& out,
                    Ctx const&) {
    for(std::size_t i = 0; i < Ring::size; ++i) {
        Ring::put(out.frame, i, static_cast<Pixel>(7U - i * 8U / Ring::size));
    }
}

/// Where the flames stand: position 0 is taken to be the bottom of the ring.
inline constexpr std::size_t bottom = 0;

/// Two flames climbing the two sides from the bottom. Hot core in slot 0, a band of red-hot,
/// embers in slot 1; the height is a smoothed random walk.
constexpr void fire(Output&    out,
                    Ctx const& ctx) {
    for(std::uint32_t side = 0; side < 2; ++side) {
        auto const height = 5U
                          + (hash(ctx.step / 2U, side) % 10U + hash(ctx.step / 2U + 1U, side) % 10U
                             + hash(ctx.step, side + 2U) % 3U)
                              / 2U;
        for(std::uint32_t k = 0; k < height; ++k) {
            auto const index
              = side == 0 ? (bottom + k) % Ring::size : (bottom + Ring::size - 1U - k) % Ring::size;
            auto const pixel = k * 3U < height      ? Pixel::white
                             : k * 3U < height * 2U ? Pixel::red
                                                    : Pixel::base;
            Ring::put(out.frame, index, pixel);
        }
    }
    // a flame does not move at one speed: now and then it snaps, mostly it wafts
    constexpr std::array flicker{Ktd::FadeRate::ms63,
                                 Ktd::FadeRate::ms125,
                                 Ktd::FadeRate::ms125,
                                 Ktd::FadeRate::ms250};
    out.fade = flicker[hash(ctx.step, 9) % flicker.size()];
}

/// A Larson scanner over the whole ring, there and back.
constexpr void bounce(Output&    out,
                      Ctx const& ctx) {
    constexpr std::uint32_t span = 2U * (Ring::size - 2U);

    auto const t    = ctx.step % span;
    auto const head = t < Ring::size - 1U ? t : span - t;
    Ring::put(out.frame, head, Pixel::white);
    Ring::put(out.frame, head + 1U, Pixel::white);
}

/// Three hands at 1 : 5 : 25, red, green and blue. Where they cross they add up - yellow, cyan,
/// magenta, white - because a pixel's colour is one slot choice per channel and Ring::mix ORs.
constexpr void spinner(Output&    out,
                       Ctx const& ctx) {
    auto const hand = [&](std::uint32_t at, std::uint32_t width, Pixel pixel) {
        for(std::uint32_t w = 0; w < width; ++w) {
            Ring::mix(out.frame, (at + w) % Ring::size, pixel);
        }
    };
    hand(ctx.step / 25U, 4, Pixel::red);
    hand(ctx.step / 5U, 3, Pixel::green);
    hand(ctx.step, 2, Pixel::blue);
}

/// Blocks of the palette's two colours going round. Made for Tricolore, where each third of the
/// ring has a box of its own.
constexpr void wave(Output&    out,
                    Ctx const& ctx) {
    for(std::size_t i = 0; i < Ring::size; ++i) {
        Ring::put(out.frame, i, ((i + ctx.step) / 4U) % 2U == 0 ? Pixel::white : Pixel::base);
    }
}

/// EXPERIMENTAL. A gradient from slot 1 to slot 0 round the ring, out of a part that has no
/// in-between: each LED is switched between the two on successive wire frames with a duty that
/// grows with its position, and the fade engine - an exponential low-pass that cannot be turned
/// off - averages it. The data sheet says nothing about retargeting a fade in flight, so this is
/// judged on the bench; the three-bit reversal spreads the on-frames to keep the ripple down.
constexpr void gradient(Output&    out,
                        Ctx const& ctx) {
    constexpr std::array<std::uint8_t, 8> reversed{0, 4, 2, 6, 1, 5, 3, 7};

    auto const slice = reversed[ctx.phase % 8U];
    for(std::size_t i = 0; i < Ring::size; ++i) {
        auto const duty = ((i + ctx.step) % Ring::size) * 9U / Ring::size;   // 0 .. 8
        Ring::put(out.frame, i, slice < duty ? Pixel::white : Pixel::base);
    }
}

/// Three comets, red, green and blue, at three speeds and the green one the other way round.
/// Only the heads are written: the tails are the fade, and where heads meet they add up.
constexpr void meteors(Output&    out,
                       Ctx const& ctx) {
    auto const back = Ring::size - 1U - (ctx.step / 2U) % Ring::size;
    for(std::uint32_t w = 0; w < 2; ++w) {
        Ring::mix(out.frame, (ctx.step + w) % Ring::size, Pixel::red);
        Ring::mix(out.frame, (back + w) % Ring::size, Pixel::green);
        Ring::mix(out.frame, (ctx.step / 3U + 10U + w) % Ring::size, Pixel::blue);
    }
}

/// A triangle wave, 0..255..0 over 256: all the trigonometry the plasma needs.
[[nodiscard]] constexpr std::uint32_t triangle(std::uint32_t x) {
    x %= 256U;
    return x < 128U ? x * 2U : (255U - x) * 2U;
}

/// Two waves of whole numbers of periods round the ring (so there is no seam), drifting against
/// each other; their sum picks the hue. Six colours is coarse, the fade smooths the borders.
constexpr void plasma(Output&    out,
                      Ctx const& ctx) {
    for(std::size_t i = 0; i < Ring::size; ++i) {
        auto const angle = static_cast<std::uint32_t>(i) * 256U / Ring::size;
        auto const v     = triangle(angle * 2U + ctx.step * 5U)
                         + triangle(angle * 3U + 256U - (ctx.step * 3U) % 256U)
                         + triangle(angle + ctx.step * 2U);
        Ring::put(out.frame,
                  i,
                  Ring::hueOrder[(v * Ring::hueOrder.size() / 384U + ctx.step / 24U)
                                 % Ring::hueOrder.size()]);
    }
}

/// A drop somewhere on the ring, and the two wave fronts running away from it until they meet
/// on the far side. A new drop, in the next hue, every 16 steps.
constexpr void ripple(Output&    out,
                      Ctx const& ctx) {
    constexpr std::uint32_t life = 16;

    auto const drop   = ctx.step / life;
    auto const radius = ctx.step % life;
    auto const centre = hash(drop, 7) % Ring::size;
    auto const pixel  = Ring::hueOrder[drop % Ring::hueOrder.size()];
    Ring::put(out.frame, (centre + radius) % Ring::size, pixel);
    Ring::put(out.frame, (centre + Ring::size - radius) % Ring::size, pixel);
    if(radius == 0) { Ring::put(out.frame, centre, Pixel::white); }
}

/// Drops running from the top of the ring down one side or the other into the bottom
/// (`Bottom`, further down). Four of them on the way at any time.
constexpr void rain(Output&    out,
                    Ctx const& ctx) {
    constexpr std::uint32_t fall = 20;   // 16 on the ring, 4 of pause
    constexpr std::array    drops{Pixel::white, Pixel::cyan, Pixel::blue, Pixel::cyan};

    for(std::uint32_t d = 0; d < drops.size(); ++d) {
        auto const t    = ctx.step + d * 5U;
        auto const pos  = t % fall;
        auto const left = hash(t / fall, d) % 2U == 0;
        if(pos > Ring::size / 2U) { continue; }
        Ring::mix(out.frame, left ? Ring::size / 2U - pos : Ring::size / 2U + 1U + pos, drops[d]);
    }
}

/// Lub-dub: two flashes on a fast fade, then a long rest on a slow one.
constexpr void heartbeat(Output&    out,
                         Ctx const& ctx) {
    auto const t = ctx.step % 10U;
    if(t == 0 || t == 2) {
        Ring::fill(out.frame, t == 0 ? Pixel::white : Pixel::red);
        out.fade = Ktd::FadeRate::ms31;
    } else {
        out.fade = t == 1 ? Ktd::FadeRate::ms63 : Ktd::FadeRate::ms250;
    }
}

/// Two beams, opposite each other, sweeping over a ring that glows in slot 1.
constexpr void lighthouse(Output&    out,
                          Ctx const& ctx) {
    Ring::fill(out.frame, Pixel::base);
    for(std::uint32_t w = 0; w < 5; ++w) {
        Ring::put(out.frame, (ctx.step + w) % Ring::size, Pixel::white);
        Ring::put(out.frame, (ctx.step + Ring::size / 2U + w) % Ring::size, Pixel::white);
    }
}

/// Two new LEDs a step, anywhere, in any of the six hues; everything else is left to fade out.
constexpr void confetti(Output&    out,
                        Ctx const& ctx) {
    for(std::uint32_t k = 0; k < 2; ++k) {
        auto const h = hash(ctx.step, k + 11U);
        Ring::put(out.frame, h % Ring::size, Ring::hueOrder[(h >> 8U) % Ring::hueOrder.size()]);
    }
}

/// Red double flash on one half, blue double flash on the other.
constexpr void police(Output&    out,
                      Ctx const& ctx) {
    auto const t = ctx.step % 8U;
    if(t % 2U != 0 || t == 6U) { return; }
    // t: 0, 2 -> first half; 4 -> second half, which gets its second flash from t == 6 next door
    auto const second = t == 4U;
    for(std::size_t i = 0; i < Ring::size; ++i) {
        if((i < Ring::size / 2U) != second) {
            Ring::put(out.frame, i, second ? Pixel::blue : Pixel::red);
        }
    }
}

/// Stained glass: random colours, mirrored left to right about the bottom, melting into the next
/// set on a slow fade.
constexpr void kaleido(Output&    out,
                       Ctx const& ctx) {
    for(std::uint32_t k = 0; k <= Ring::size / 2U; ++k) {
        auto const h = hash(ctx.step, k / 2U + 23U);
        if(h % 4U == 0) { continue; }
        auto const pixel = Ring::hueOrder[(h >> 8U) % Ring::hueOrder.size()];
        Ring::put(out.frame, (bottom + k) % Ring::size, pixel);
        Ring::put(out.frame, (bottom + Ring::size - k) % Ring::size, pixel);
    }
}

/// Every fourth LED red and turning one way, every fourth blue and turning the other; magenta
/// where the teeth meet.
constexpr void gears(Output&    out,
                     Ctx const& ctx) {
    for(std::size_t i = 0; i < Ring::size; ++i) {
        if((i + ctx.step) % 4U == 0) { Ring::mix(out.frame, i, Pixel::red); }
        if((i + 4U - ctx.step % 4U) % 4U == 0) { Ring::mix(out.frame, i, Pixel::blue); }
    }
}

/// LEDs drop in from the far end and pile up from position 0 until the ring is full, then it
/// all starts over. The pile is slot 1, the one on its way slot 0.
constexpr void stack(Output&    out,
                     Ctx const& ctx) {
    constexpr std::uint32_t total = Ring::size * (Ring::size + 1U) / 2U + 8U;   // + a full rest

    auto          t     = ctx.step % total;
    std::uint32_t piled = 0;
    while(piled < Ring::size && t >= Ring::size - piled) {
        t -= static_cast<std::uint32_t>(Ring::size) - piled;
        ++piled;
    }
    for(std::uint32_t i = 0; i < piled; ++i) { Ring::put(out.frame, i, Pixel::base); }
    if(piled < Ring::size) { Ring::put(out.frame, Ring::size - 1U - t, Pixel::white); }
}

// ---- patterns that are mostly the fade engine ----------------------------------------------
// The part cross-fades every change of selection or current, LED by LED, on a time constant
// of 31 ms to 4 s that may be changed at any time, even in mid-fade (data sheet, "Exponential
// Fade Rate"). To the eye a rise is over in half a time constant and a fall takes four to six,
// so these draw little and seldom and let the chip do the moving.

/// A few lights coming up somewhere, then dying away for much longer than they took to come:
/// lit on a 500 ms rate, left to go out on a 4 s one.
constexpr void fireflies(Output&    out,
                         Ctx const& ctx) {
    if(ctx.step % 3U != 0) {
        out.fade = Ktd::FadeRate::ms4000;
        return;
    }
    out.fade = Ktd::FadeRate::ms500;
    for(std::uint32_t k = 0; k < 4; ++k) {
        auto const h = hash(ctx.step, k + 31U);
        Ring::put(out.frame, h % Ring::size, (h >> 8U) % 3U == 0 ? Pixel::base : Pixel::white);
    }
}

/// Every pair of LEDs takes a new corner of the box now and then, and takes four seconds
/// getting there: the ring never stands still and never moves.
constexpr void drift(Output&    out,
                     Ctx const& ctx) {
    for(std::size_t i = 0; i < Ring::size; ++i) {
        // a third of the pairs change per step, so that there is always something under way
        auto const pair  = static_cast<std::uint32_t>(i / 2U);
        auto const epoch = (ctx.step + pair) / 3U;
        Ring::put(out.frame, i, static_cast<Pixel>(hash(epoch, pair + 41U) % 8U));
    }
}

/// An arc that comes in and goes out like the tide, its edge a second wide.
constexpr void tide(Output&    out,
                    Ctx const& ctx) {
    constexpr std::uint32_t half = Ring::size + 4U;

    auto const t     = ctx.step % (2U * half);
    auto const count = t < half ? t : 2U * half - t;
    Ring::fill(out.frame, Pixel::base);
    for(std::uint32_t k = 0; k < count && k < Ring::size; ++k) {
        // from the bottom up both sides at once
        Ring::put(out.frame,
                  k % 2U == 0 ? (bottom + k / 2U) % Ring::size
                              : (bottom + Ring::size - 1U - k / 2U) % Ring::size,
                  Pixel::white);
    }
}

/// The whole ring in one colour, and then in the next: the chip cross-fades all 93 LEDs.
constexpr void wash(Output&    out,
                    Ctx const& ctx) {
    Ring::fill(out.frame, Ring::hueOrder[ctx.step % Ring::hueOrder.size()]);
}

/// A colour wiping round over the one before it, the border between them soft.
constexpr void wipe(Output&    out,
                    Ctx const& ctx) {
    auto const lap  = ctx.step / Ring::size;
    auto const edge = ctx.step % Ring::size;
    for(std::size_t i = 0; i < Ring::size; ++i) {
        Ring::put(out.frame,
                  i,
                  Ring::hueOrder[(i <= edge ? lap + 1U : lap) % Ring::hueOrder.size()]);
    }
}

/// The comet again, on a one-second fade: the tail goes most of the way round.
constexpr void halo(Output&    out,
                    Ctx const& ctx) {
    Ring::put(out.frame, ctx.step % Ring::size, Pixel::white);
    Ring::put(out.frame, (ctx.step + Ring::size / 2U) % Ring::size, Pixel::base);
}

/// The three drivers' thirds of the ring breathing one after the other.
constexpr void trio(Output&    out,
                    Ctx const& ctx) {
    for(std::size_t i = 0; i < Ring::size; ++i) {
        if(Ring::wiring[i].chip == ctx.step % Ring::chips) {
            Ring::put(out.frame, i, Pixel::white);
        }
    }
}

/// Plasma, slowed right down and left to a two-second fade.
constexpr void silk(Output&    out,
                    Ctx const& ctx) {
    plasma(out, {.step = ctx.step * 4U, .phase = ctx.phase});
}

/// `count` LEDs from `first` on: the encoder's read-out while a setting is being changed.
constexpr void dial(Frame&      frame,
                    std::size_t first,
                    std::size_t count,
                    Pixel       pixel) {
    for(std::size_t i = 0; i < count && i < Ring::size; ++i) {
        Ring::put(frame, (first + i) % Ring::size, pixel);
    }
}

struct Description {
    std::string_view          name;
    Fn                        draw{};
    std::chrono::milliseconds period{};
    Ktd::FadeRate             fade{};
    Palette::Id               palette{};
    /// Redrawn for every frame that went out, not only once a step.
    bool perFrame{};
};

using namespace std::chrono_literals;

inline constexpr std::array all{
  Description{"Chase", chase, 100ms, Ktd::FadeRate::ms1000, Palette::Id::spectrum, true},
  Description{"Comet", comet, 60ms, Ktd::FadeRate::ms250, Palette::Id::ice},
  Description{"Rainbow", rainbow, 120ms, Ktd::FadeRate::ms125, Palette::Id::spectrum},
  Description{"Theatre", theatre, 150ms, Ktd::FadeRate::ms63, Palette::Id::candy},
  Description{"Sparkle", sparkle, 90ms, Ktd::FadeRate::ms125, Palette::Id::pastel},
  Description{"Breathe", breathe, 500ms, Ktd::FadeRate::ms1000, Palette::Id::ember},
  Description{"Arcs", arcs, 1000ms, Ktd::FadeRate::ms500, Palette::Id::wheel},
  Description{"Fire", fire, 90ms, Ktd::FadeRate::ms125, Palette::Id::ember},
  Description{"Bounce", bounce, 40ms, Ktd::FadeRate::ms250, Palette::Id::sunset},
  Description{"Spinner", spinner, 50ms, Ktd::FadeRate::ms125, Palette::Id::spectrum},
  Description{"Wave", wave, 150ms, Ktd::FadeRate::ms250, Palette::Id::tricolore},
  Description{"Gradient", gradient, 200ms, Ktd::FadeRate::ms31, Palette::Id::sunset, true},
  Description{"Meteors", meteors, 45ms, Ktd::FadeRate::ms250, Palette::Id::spectrum},
  Description{"Plasma", plasma, 80ms, Ktd::FadeRate::ms250, Palette::Id::spectrum},
  Description{"Ripple", ripple, 70ms, Ktd::FadeRate::ms250, Palette::Id::spectrum},
  Description{"Rain", rain, 70ms, Ktd::FadeRate::ms125, Palette::Id::spectrum},
  Description{"Heartbeat", heartbeat, 120ms, Ktd::FadeRate::ms250, Palette::Id::lava},
  Description{"Lighthouse", lighthouse, 70ms, Ktd::FadeRate::ms125, Palette::Id::gold},
  Description{"Confetti", confetti, 90ms, Ktd::FadeRate::ms500, Palette::Id::spectrum},
  Description{"Police", police, 70ms, Ktd::FadeRate::ms31, Palette::Id::spectrum},
  Description{"Kaleido", kaleido, 1500ms, Ktd::FadeRate::ms500, Palette::Id::duo},
  Description{"Gears", gears, 180ms, Ktd::FadeRate::ms63, Palette::Id::neon},
  Description{"Stack", stack, 35ms, Ktd::FadeRate::ms63, Palette::Id::aurora},
  Description{"Fireflies", fireflies, 700ms, Ktd::FadeRate::ms4000, Palette::Id::forest},
  Description{"Drift", drift, 1500ms, Ktd::FadeRate::ms4000, Palette::Id::duo},
  Description{"Tide", tide, 220ms, Ktd::FadeRate::ms1000, Palette::Id::ocean},
  Description{"Wash", wash, 5000ms, Ktd::FadeRate::ms2000, Palette::Id::spectrum},
  Description{"Wipe", wipe, 110ms, Ktd::FadeRate::ms500, Palette::Id::spectrum},
  Description{"Halo", halo, 110ms, Ktd::FadeRate::ms1000, Palette::Id::ice},
  Description{"Trio", trio, 2500ms, Ktd::FadeRate::ms2000, Palette::Id::thirds},
  Description{"Silk", silk, 900ms, Ktd::FadeRate::ms2000, Palette::Id::aurora},
};

[[nodiscard]] constexpr Output draw(Description const& p,
                                    Ctx const&         ctx) {
    Output out{.frame = {}, .fade = p.fade};
    p.draw(out, ctx);
    return out;
}

// The chase, byte for byte what the firmware before the pattern engine put on the wire for its
// first frame: red at 0, yellow at 7, green at 13, cyan at 20, blue at 26, magenta off the end.
static_assert(draw(all[0],
                   {
})
                .frame
              == Frame{{{0x00,
                         0x90,
                         0x00,
                         0x00,
                         0x0B,
                         0x00},
                        {0xD0,
                         0x00,
                         0x00,
                         0x00,
                         0x00,
                         0x0C},
                        {0x00,
                         0x00,
                         0x0E,
                         0x00,
                         0x00,
                         0x00}}});

// crossing hands add up
static_assert([] {
    Frame f{};
    Ring::mix(f, 5, Pixel::red);
    Ring::mix(f, 5, Pixel::blue);
    Frame g{};
    Ring::put(g, 5, Pixel::magenta);
    return f == g;
}());

// every pattern stays on the ring and leaves the unused module of driver 1 (B4) alone. One
// constant per pattern, because all of them in one expression run into the compiler's
// constant-evaluation step limit.
template<std::size_t I>
inline constexpr bool staysOnRing = [] {
    for(std::uint32_t step = 0; step < 40; ++step) {
        auto const out = draw(all[I], {.step = step * 13U, .phase = step * 7U});
        if((out.frame[1][3] & 0x0FU) != 0) { return false; }
        if(out.frame[0][5] != 0 || (out.frame[2][5]) != 0) { return false; }
    }
    return true;
}();

static_assert([] {
    bool ok = true;
    for(std::size_t i = 0; i < all.size(); ++i) {
        // a switch over I would do; an index sequence keeps it to one line
        ok = ok && [&]<std::size_t... Is>(std::index_sequence<Is...>) {
            return ((Is != i || staysOnRing<Is>) && ...);
        }(std::make_index_sequence<all.size()>{});
    }
    return ok;
}());

}   // namespace Patterns
