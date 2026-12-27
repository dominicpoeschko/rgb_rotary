#pragma once
#include "Palette.hpp"
#include "Patterns.hpp"
#include "Ring.hpp"
//

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string_view>
#include <utility>

/// What the ring does when it is not a lamp. An app is told of turns and of the button, and
/// draws a Scene when asked; like the lamp, none of them touches hardware.
///
/// They all draw in Spectrum (white on black: the eight saturated colours) unless they say
/// otherwise, so a Pixel is the colour its name says.
namespace Apps {

using Ring::Pixel;
using namespace std::chrono_literals;

struct Scene {
    Ring::Frame   frame{};
    Ktd::FadeRate fade{Ktd::FadeRate::ms125};
    Palette::Box  box{Palette::all[0].box};
};

/// What an app has to say about itself, for the log and the remote control: a state (an index
/// into names of its own) and a number - seconds left, level, beats a minute, ...
struct Info {
    std::uint8_t  state{};
    std::uint32_t value{};
};

/// Position 0 is the bottom of the ring (Patterns::Bottom) and the wiring runs clockwise, so
/// this is twelve o'clock.
inline constexpr std::size_t top = (Patterns::bottom + Ring::size / 2U + 1U) % Ring::size;

/// A light that follows the knob one LED a detent - and that can be thrown: turn fast enough
/// for the encoder's acceleration to kick in and it keeps going, slowing down on its own. The
/// tail is the chip's fade; the colour says how fast it is.
template<typename Clock>
struct Spin {
    using TimePoint = typename Clock::time_point;

    void enter(TimePoint now) {
        velocity_ = 0;
        last_     = now;
    }

    void turn(std::int32_t delta,
              TimePoint) {
        if(std::abs(delta) < 2) {
            // by hand: exactly one LED, and a hand on the knob stops the coasting
            position_ += delta * unit;
            velocity_ = 0;
        } else {
            velocity_ = std::clamp(velocity_ + delta * push, -maxVelocity, maxVelocity);
        }
    }

    void action(TimePoint) { velocity_ = 0; }

    [[nodiscard]] Info info(TimePoint) const {
        return {.state = 0, .value = static_cast<std::uint32_t>(std::abs(velocity_))};
    }

    void draw(Scene&    scene,
              TimePoint now) {
        while(now - last_ >= tick) {
            last_ += tick;
            position_ += velocity_;
            velocity_ = velocity_ * 63 / 64;
        }
        auto const n    = static_cast<std::int32_t>(Ring::size) * unit;
        position_       = ((position_ % n) + n) % n;
        auto const head = static_cast<std::size_t>(position_ / unit);

        auto const speed = static_cast<std::size_t>(std::abs(velocity_));
        auto const pixel = speed == 0
                           ? Pixel::white
                           : Ring::hueOrder[std::min(speed * Ring::hueOrder.size()
                                                       / static_cast<std::size_t>(maxVelocity),
                                                     Ring::hueOrder.size() - 1U)];
        Ring::put(scene.frame, head, pixel);
        Ring::put(scene.frame, (head + 1U) % Ring::size, pixel);
        scene.fade = Ktd::FadeRate::ms250;
    }

private:
    static constexpr std::int32_t              unit        = 256;   ///< position units per LED
    static constexpr std::int32_t              push        = 24;    ///< velocity per detent
    static constexpr std::int32_t              maxVelocity = 640;   ///< 2.5 LEDs a tick
    static constexpr std::chrono::milliseconds tick{10};

    std::int32_t position_{};
    std::int32_t velocity_{};
    TimePoint    last_{};
};

/// A kitchen timer. Turn to set the minutes, one LED each; press to start, press to pause. A
/// green arc is the minutes left and a magenta hand goes round once a minute for the seconds;
/// the last minute is the whole ring in red, draining in seconds. It keeps running while another app is up (Ui sees to that
/// and comes back here when it is done).
template<typename Clock>
struct Timer {
    using TimePoint = typename Clock::time_point;
    using Duration  = typename Clock::duration;

    enum class State : std::uint8_t { set, running, paused, done };

    static constexpr std::chrono::minutes maxTime{static_cast<int>(Ring::size)};

    void enter(TimePoint) {}

    void turn(std::int32_t delta,
              TimePoint    now) {
        switch(state_) {
        case State::set:
            minutes_ = static_cast<std::uint8_t>(
              std::clamp<std::int32_t>(minutes_ + delta, 1, static_cast<std::int32_t>(Ring::size)));
            break;
        case State::running:
            end_ = std::max(now, std::min(end_ + delta * 1min, now + maxTime));
            break;
        case State::paused:
            left_ = std::clamp<Duration>(left_ + delta * 1min, Duration{}, Duration{maxTime});
            break;
        case State::done: break;
        }
    }

    void action(TimePoint now) {
        switch(state_) {
        case State::set:
            end_   = now + minutes_ * 1min;
            state_ = State::running;
            break;
        case State::running:
            left_  = end_ - now;
            state_ = State::paused;
            break;
        case State::paused:
            end_   = now + left_;
            state_ = State::running;
            break;
        case State::done: state_ = State::set; break;
        }
    }

    /// True once, when the time is up.
    [[nodiscard]] bool expired(TimePoint now) {
        if(state_ == State::running && now >= end_) {
            state_ = State::done;
            return true;
        }
        return false;
    }

    [[nodiscard]] State state() const { return state_; }

    [[nodiscard]] std::uint8_t minutes() const { return minutes_; }

    [[nodiscard]] Info info(TimePoint now) const {
        return {.state = static_cast<std::uint8_t>(state_), .value = secondsLeft(now)};
    }

    /// Seconds to go; what was set while it has not been started.
    [[nodiscard]] std::uint32_t secondsLeft(TimePoint now) const {
        auto const left = state_ == State::set     ? Duration{minutes_ * 1min}
                        : state_ == State::paused  ? left_
                        : state_ == State::running ? std::max(end_ - now, Duration{})
                                                   : Duration{};
        return static_cast<std::uint32_t>(
          std::chrono::duration_cast<std::chrono::seconds>(left).count());
    }

    static constexpr std::array<std::string_view, 4> stateNames{"set", "running", "paused", "done"};

    [[nodiscard]] std::string_view stateName() const {
        return stateNames[static_cast<std::size_t>(state_)];
    }

    void draw(Scene&    scene,
              TimePoint now) const {
        auto const ms = [](Duration d) {
            return static_cast<std::uint32_t>(
              std::chrono::duration_cast<std::chrono::milliseconds>(d).count());
        };
        switch(state_) {
        case State::set:
            Patterns::dial(scene.frame, top, minutes_, Pixel::cyan);
            scene.fade = Ktd::FadeRate::ms63;
            break;
        case State::running:
        case State::paused:
            {
                auto const paused = state_ == State::paused;
                auto const left   = ms(paused ? left_ : std::max(end_ - now, Duration{}));
                if(left > 60'000U) {
                    // minutes: a green arc, the minute that is running included. Seconds: a
                    // magenta hand going round once a minute, backwards, as the time drains -
                    // it reaches the top as a minute falls off the arc.
                    auto const minutes = (left + 59'999U) / 60'000U;
                    Patterns::dial(scene.frame, top, minutes, paused ? Pixel::blue : Pixel::green);
                    auto const inMinute = left % 60'000U;
                    Ring::put(scene.frame,
                              (top + inMinute * Ring::size / 60'000U) % Ring::size,
                              Pixel::magenta);
                    scene.fade = Ktd::FadeRate::ms125;
                } else {
                    Patterns::dial(scene.frame,
                                   top,
                                   (left * Ring::size + 59'999U) / 60'000U,
                                   paused ? Pixel::magenta : Pixel::red);
                    scene.fade = Ktd::FadeRate::ms250;
                }
            }
            break;
        case State::done:
            if((ms(now - end_) / 300U) % 2U == 0) { Ring::fill(scene.frame, Pixel::white); }
            scene.fade = Ktd::FadeRate::ms63;
            break;
        }
    }

private:
    State        state_{};
    std::uint8_t minutes_{5};
    TimePoint    end_{};
    Duration     left_{};
};

/// A clock face: a red hour hand, a green minute hand, a blue second, adding up where they
/// cross. There is no battery behind it, so it starts at twelve and is set by hand: press for
/// the hours, press for the minutes, press to let it run.
template<typename Clock>
struct Watch {
    using TimePoint = typename Clock::time_point;

    enum class State : std::uint8_t { running, setHours, setMinutes };

    void enter(TimePoint now) {
        if(!started_) {
            started_ = true;
            base_    = now;
        }
        state_ = State::running;
    }

    void turn(std::int32_t delta,
              TimePoint    now) {
        if(state_ == State::running) { return; }
        auto const step = state_ == State::setHours ? 3600 : 60;
        auto       s    = seconds(now);
        if(state_ == State::setMinutes) { s -= s % 60; }
        offset_ = (((s + delta * step) % halfDay) + halfDay) % halfDay;
        base_   = now;
    }

    void action(TimePoint) {
        state_ = static_cast<State>((static_cast<unsigned>(state_) + 1U) % 3U);
    }

    [[nodiscard]] State state() const { return state_; }

    static constexpr std::array<std::string_view, 3> stateNames{"running",
                                                                "set hours",
                                                                "set minutes"};

    [[nodiscard]] std::string_view stateName() const {
        return stateNames[static_cast<std::size_t>(state_)];
    }

    [[nodiscard]] Info info(TimePoint now) const {
        return {.state = static_cast<std::uint8_t>(state_),
                .value = static_cast<std::uint32_t>(seconds(now))};
    }

    /// Seconds into the twelve hours.
    [[nodiscard]] std::int32_t seconds(TimePoint now) const {
        auto const run = std::chrono::duration_cast<std::chrono::seconds>(now - base_).count();
        return static_cast<std::int32_t>((offset_ + run) % halfDay);
    }

    void draw(Scene&    scene,
              TimePoint now) const {
        auto const s = static_cast<std::uint32_t>(seconds(now));
        auto const hand
          = [&](std::uint32_t at, std::uint32_t of, std::uint32_t width, Pixel pixel) {
                auto const first = at * Ring::size / of;
                for(std::uint32_t w = 0; w < width; ++w) {
                    Ring::mix(scene.frame, (top + first + w) % Ring::size, pixel);
                }
            };
        if(state_ != State::setMinutes) { hand(s, halfDay, 3, Pixel::red); }
        if(state_ != State::setHours) { hand(s % 3600U, 3600, 2, Pixel::green); }
        if(state_ == State::running) { hand(s % 60U, 60, 1, Pixel::blue); }
        scene.fade = Ktd::FadeRate::ms125;
    }

private:
    static constexpr std::int32_t halfDay = 12 * 3600;

    State        state_{};
    bool         started_{};
    TimePoint    base_{};
    std::int64_t offset_{};
};

/// Stop the light: a dot runs round, press when it is on the green mark. Every hit makes it
/// faster, turns it round and moves the mark; a miss shows the score and starts over. The
/// button counts when it goes down, not when it comes up.
template<typename Clock>
struct StopTheLight {
    using TimePoint = typename Clock::time_point;

    void enter(TimePoint now) {
        seed_  = static_cast<std::uint32_t>(now.time_since_epoch().count());
        level_ = 0;
        start(now);
    }

    void turn(std::int32_t,
              TimePoint) {}

    void action(TimePoint now) {
        if(now < resultUntil_) { return; }
        auto const at = position(now);
        won_          = at >= mark() && at < mark() + width();
        score_        = level_;
        level_        = won_ ? level_ + 1U : 0U;
        resultUntil_  = now + (won_ ? 400ms : 1800ms);
        start(resultUntil_);
    }

    [[nodiscard]] std::uint32_t level() const { return level_; }

    [[nodiscard]] Info info(TimePoint) const { return {.state = 0, .value = level_}; }

    /// The last press, while its result is still on the ring: hit or miss.
    [[nodiscard]] std::string_view result(TimePoint now) const {
        return now >= resultUntil_ ? std::string_view{"running"}
             : won_                ? std::string_view{"HIT"}
                                   : std::string_view{"miss"};
    }

    void draw(Scene&    scene,
              TimePoint now) const {
        if(now < resultUntil_) {
            if(won_) {
                Ring::fill(scene.frame, Pixel::green);
            } else {
                Patterns::dial(scene.frame, 0, std::max<std::size_t>(score_, 1), Pixel::red);
            }
            scene.fade = Ktd::FadeRate::ms63;
            return;
        }
        Patterns::dial(scene.frame, mark(), width(), Pixel::green);
        Ring::put(scene.frame, position(now) % Ring::size, Pixel::white);
        scene.fade = Ktd::FadeRate::ms31;
    }

private:
    void start(TimePoint now) { start_ = now; }

    [[nodiscard]] std::chrono::milliseconds period() const {
        return std::chrono::milliseconds{
          std::max<std::int32_t>(14, 90 - 7 * static_cast<std::int32_t>(level_))};
    }

    [[nodiscard]] std::size_t mark() const {
        return Patterns::hash(seed_, level_) % (Ring::size - 3U);
    }

    [[nodiscard]] std::size_t width() const { return level_ < 4U ? 3U : level_ < 9U ? 2U : 1U; }

    [[nodiscard]] std::size_t position(TimePoint now) const {
        auto const steps
          = static_cast<std::size_t>(std::max<std::int64_t>((now - start_) / period(), 0))
          % Ring::size;
        return level_ % 2U == 0 ? steps : Ring::size - 1U - steps;
    }

    std::uint32_t seed_{};
    std::uint32_t level_{};
    std::uint32_t score_{};
    bool          won_{};
    TimePoint     start_{};
    TimePoint     resultUntil_{};
};

/// Simon: the ring is four coloured quarters. It plays a sequence, you play it back - turn to
/// a quarter (it shows as a dotted arc), press to say it. One longer each round; a wrong one
/// shows the score in red and starts over.
template<typename Clock>
struct Simon {
    using TimePoint = typename Clock::time_point;

    enum class State : std::uint8_t { showing, input, wrong };

    void enter(TimePoint now) {
        seed_   = static_cast<std::uint32_t>(now.time_since_epoch().count());
        length_ = 1;
        show(now + 600ms);
    }

    void turn(std::int32_t delta,
              TimePoint) {
        if(state_ != State::input) { return; }
        cursor_
          = static_cast<std::uint8_t>((cursor_ + (delta > 0 ? 1U : quarters - 1U)) % quarters);
    }

    void action(TimePoint now) {
        if(state_ != State::input || now < flashUntil_) { return; }
        flashUntil_ = now + 250ms;
        if(cursor_ != note(index_)) {
            state_ = State::wrong;
            since_ = now;
            return;
        }
        if(++index_ == length_) {
            ++length_;
            show(now + 900ms);
        }
    }

    [[nodiscard]] std::uint32_t length() const { return length_; }

    [[nodiscard]] Info info(TimePoint) const {
        return {.state = static_cast<std::uint8_t>(index_), .value = length_};
    }

    static constexpr std::array<std::string_view, 3> stateNames{"showing", "your turn", "wrong"};

    [[nodiscard]] std::string_view stateName() const {
        return stateNames[static_cast<std::size_t>(state_)];
    }

    /// How many of the round have been played back, and which quarter the knob is on.
    [[nodiscard]] std::uint32_t played() const { return index_; }

    [[nodiscard]] std::uint8_t cursor() const { return cursor_; }

    void draw(Scene&    scene,
              TimePoint now) {
        scene.fade = Ktd::FadeRate::ms63;
        switch(state_) {
        case State::showing:
            {
                if(now < flashUntil_) { quarter(scene.frame, cursor_, 1); }
                if(now < since_) { return; }
                auto const t = static_cast<std::uint32_t>((now - since_) / 1ms);
                if(t / noteMs >= length_) {
                    state_ = State::input;
                    index_ = 0;
                    return;
                }
                if(t % noteMs < noteMs * 2U / 3U) { quarter(scene.frame, note(t / noteMs), 1); }
            }
            break;
        case State::input: quarter(scene.frame, cursor_, now < flashUntil_ ? 1 : 2); break;
        case State::wrong:
            if(now - since_ < 700ms) {
                Ring::fill(scene.frame, Pixel::red);
            } else if(now - since_ < 2500ms) {
                Patterns::dial(scene.frame, 0, length_ - 1U, Pixel::red);
            } else {
                enter(now);
            }
            break;
        }
    }

private:
    static constexpr std::uint8_t  quarters = 4;
    static constexpr std::uint32_t noteMs   = 480;
    static constexpr std::array    colours{Pixel::red, Pixel::green, Pixel::blue, Pixel::yellow};

    void show(TimePoint from) {
        state_ = State::showing;
        since_ = from;
    }

    [[nodiscard]] std::uint8_t note(std::uint32_t i) const {
        return static_cast<std::uint8_t>(Patterns::hash(seed_, i) % quarters);
    }

    /// Quarter `q`, every `stride`-th LED of it.
    static void quarter(Ring::Frame& frame,
                        std::uint8_t q,
                        std::size_t  stride) {
        auto const first = q * Ring::size / quarters;
        auto const last  = (q + 1U) * Ring::size / quarters;
        for(std::size_t i = first; i < last; i += stride) { Ring::put(frame, i, colours[q]); }
    }

    State         state_{};
    std::uint32_t seed_{};
    std::uint32_t length_{1};
    std::uint32_t index_{};
    std::uint8_t  cursor_{};
    TimePoint     since_{};
    TimePoint     flashUntil_{};
};

/// A lamp in one colour - any colour, not one of a palette's eight: the whole ring takes slot 0
/// and the knob moves slot 0 round the colour wheel. Click for the other mode, where the knob
/// goes from a warm white to a cold one.
template<typename Clock>
struct Mood {
    using TimePoint = typename Clock::time_point;

    void enter(TimePoint) {}

    void turn(std::int32_t delta,
              TimePoint) {
        if(white_) {
            warmth_ = std::clamp<std::int32_t>(warmth_ + delta, 0, warmthSteps);
        } else {
            auto const turnOf = static_cast<std::int32_t>(Palette::hueTurn);
            hue_              = (((hue_ + delta * hueStep) % turnOf) + turnOf) % turnOf;
        }
    }

    void action(TimePoint) { white_ = !white_; }

    [[nodiscard]] Info info(TimePoint) const {
        return {.state = static_cast<std::uint8_t>(white_ ? 1 : 0),
                .value = static_cast<std::uint32_t>(white_ ? warmth_ : hue_)};
    }

    void draw(Scene& scene,
              TimePoint) const {
        Ring::fill(scene.frame, Pixel::white);
        scene.fade = Ktd::FadeRate::ms250;
        if(white_) {
            constexpr Palette::Rgb warm{255, 130, 30};
            constexpr Palette::Rgb cold{190, 215, 255};
            auto const             mix = [&](std::uint8_t a, std::uint8_t b) {
                return static_cast<std::uint8_t>(a + (b - a) * warmth_ / warmthSteps);
            };
            scene.box.slot0 = {mix(warm.r, cold.r), mix(warm.g, cold.g), mix(warm.b, cold.b)};
        } else {
            scene.box.slot0 = Palette::hue(static_cast<std::uint32_t>(hue_));
        }
    }

private:
    static constexpr std::int32_t hueStep     = 24;   ///< 64 detents round the wheel
    static constexpr std::int32_t warmthSteps = 16;

    bool         white_{};
    std::int32_t hue_{};
    std::int32_t warmth_{4};
};

/// Something to settle an argument with: the ring in two to six coloured parts, click, and a
/// light runs round, slows down and stops on one of them. Turn for the number of parts.
template<typename Clock>
struct Decide {
    using TimePoint = typename Clock::time_point;

    void enter(TimePoint now) {
        seed_    = static_cast<std::uint32_t>(now.time_since_epoch().count());
        spun_    = false;
        spinEnd_ = now;
    }

    void turn(std::int32_t delta,
              TimePoint    now) {
        if(now < spinEnd_) { return; }
        parts_ = std::clamp<std::int32_t>(parts_ + (delta > 0 ? 1 : -1), 2, 6);
        spun_  = false;
    }

    void action(TimePoint now) {
        if(now < spinEnd_) { return; }
        seed_   = Patterns::hash(seed_, static_cast<std::uint32_t>(now.time_since_epoch().count()));
        travel_ = 3U * Ring::size + seed_ % Ring::size;
        from_   = at_;
        spinStart_ = now;
        spinEnd_   = now + spinTime;
        spun_      = true;
    }

    [[nodiscard]] Info info(TimePoint now) const {
        return {.state = static_cast<std::uint8_t>(now < spinEnd_ ? 1
                                                   : spun_        ? 2
                                                                  : 0),
                .value
                = spun_ && now >= spinEnd_ ? part(at_) + 1U : static_cast<std::uint32_t>(parts_)};
    }

    void draw(Scene&    scene,
              TimePoint now) {
        scene.fade = Ktd::FadeRate::ms63;
        if(now < spinEnd_) {
            // decelerating: the distance covered is 1 - (1 - t)^2 of the whole
            auto const t    = static_cast<std::uint32_t>((now - spinStart_) * 1000 / spinTime);
            auto const left = (1000U - t) * (1000U - t) / 1000U;
            at_             = (from_ + travel_ * (1000U - left) / 1000U) % Ring::size;
            arcs(scene.frame);
            Ring::put(scene.frame, at_, Pixel::white);
            return;
        }
        if(!spun_) {
            arcs(scene.frame);
            return;
        }
        // the winner, blinking
        if(((now - spinEnd_) / 350ms) % 2 == 0) {
            auto const p = part(at_);
            Patterns::dial(scene.frame, first(p), first(p + 1U) - first(p), colour(p));
        }
    }

private:
    static constexpr std::chrono::milliseconds spinTime{3500};

    [[nodiscard]] std::size_t first(std::size_t p) const {
        return p * Ring::size / static_cast<std::size_t>(parts_);
    }

    [[nodiscard]] std::uint32_t part(std::size_t index) const {
        return static_cast<std::uint32_t>(index * static_cast<std::size_t>(parts_) / Ring::size);
    }

    [[nodiscard]] static Pixel colour(std::size_t p) {
        return Ring::hueOrder[p % Ring::hueOrder.size()];
    }

    void arcs(Ring::Frame& frame) const {
        for(std::size_t i = 0; i < Ring::size; ++i) { Ring::put(frame, i, colour(part(i))); }
    }

    std::int32_t  parts_{2};
    std::uint32_t seed_{};
    std::uint32_t travel_{};
    std::size_t   from_{};
    std::size_t   at_{};
    bool          spun_{};
    TimePoint     spinStart_{};
    TimePoint     spinEnd_{};
};

/// How fast are you: press, wait for the ring to go green, press again. The answer is an arc,
/// 20 ms an LED - green under 250 ms, yellow under 400. Pressing before it is green is red.
/// The button counts when it goes down.
template<typename Clock>
struct Reaction {
    using TimePoint = typename Clock::time_point;

    enum class State : std::uint8_t { idle, waiting, go, result, early };

    void enter(TimePoint) { state_ = State::idle; }

    void turn(std::int32_t,
              TimePoint) {}

    void action(TimePoint now) {
        switch(state_) {
        case State::idle:
        case State::result:
        case State::early:
            seed_
              = Patterns::hash(seed_, static_cast<std::uint32_t>(now.time_since_epoch().count()));
            at_    = now + 1500ms + (seed_ % 3500U) * 1ms;
            state_ = State::waiting;
            break;
        case State::waiting: state_ = now < at_ ? State::early : State::go; [[fallthrough]];
        case State::go:
            if(state_ == State::go) {
                ms_    = static_cast<std::uint32_t>((now - at_) / 1ms);
                state_ = State::result;
            }
            break;
        }
    }

    [[nodiscard]] Info info(TimePoint) const {
        return {.state = static_cast<std::uint8_t>(state_), .value = ms_};
    }

    void draw(Scene&    scene,
              TimePoint now) {
        scene.fade = Ktd::FadeRate::ms31;
        if(state_ == State::waiting && now >= at_) { state_ = State::go; }
        switch(state_) {
        case State::idle:    Ring::put(scene.frame, top, Pixel::blue); break;
        case State::waiting: break;
        case State::go:      Ring::fill(scene.frame, Pixel::green); break;
        case State::early:   Ring::fill(scene.frame, Pixel::red); break;
        case State::result:
            Patterns::dial(scene.frame,
                           0,
                           std::clamp<std::size_t>(ms_ / 20U, 1, Ring::size),
                           ms_ < 250U   ? Pixel::green
                           : ms_ < 400U ? Pixel::yellow
                                        : Pixel::red);
            break;
        }
    }

private:
    State         state_{};
    std::uint32_t seed_{1};
    std::uint32_t ms_{};
    TimePoint     at_{};
};

/// A metronome to look at: turn for the tempo, click to start and stop. The one is the whole
/// ring, two, three and four a quarter of it each. Stopped, the ring shows the tempo as an arc.
template<typename Clock>
struct Metronome {
    using TimePoint = typename Clock::time_point;

    void enter(TimePoint) { running_ = false; }

    void turn(std::int32_t delta,
              TimePoint) {
        bpm_ = std::clamp(bpm_ + delta, minBpm, maxBpm);
    }

    void action(TimePoint now) {
        running_ = !running_;
        start_   = now;
    }

    [[nodiscard]] Info info(TimePoint) const {
        return {.state = static_cast<std::uint8_t>(running_ ? 1 : 0),
                .value = static_cast<std::uint32_t>(bpm_)};
    }

    void draw(Scene&    scene,
              TimePoint now) const {
        scene.fade = Ktd::FadeRate::ms31;
        if(!running_) {
            Patterns::dial(
              scene.frame,
              0,
              static_cast<std::size_t>((bpm_ - minBpm) * static_cast<std::int32_t>(Ring::size)
                                       / (maxBpm - minBpm))
                + 1U,
              Pixel::blue);
            return;
        }
        auto const period = std::chrono::microseconds{60'000'000 / bpm_};
        auto const since  = now - start_;
        auto const beat   = static_cast<std::uint32_t>(since / period);
        if(since - beat * period > flash) { return; }
        if(beat % 4U == 0) {
            Ring::fill(scene.frame, Pixel::white);
        } else {
            Patterns::dial(scene.frame,
                           (beat % 4U) * Ring::size / 4U,
                           Ring::size / 4U,
                           Pixel::cyan);
        }
    }

private:
    static constexpr std::int32_t              minBpm = 30;
    static constexpr std::int32_t              maxBpm = 240;
    static constexpr std::chrono::milliseconds flash{70};

    std::int32_t bpm_{100};
    bool         running_{};
    TimePoint    start_{};
};

/// Click: go. Click: stop. A blue second hand, and a green LED for every minute gone. Turning
/// the knob while it is stopped sets it back to nought.
template<typename Clock>
struct Stopwatch {
    using TimePoint = typename Clock::time_point;
    using Duration  = typename Clock::duration;

    void enter(TimePoint) {}

    void turn(std::int32_t,
              TimePoint) {
        if(!running_) { total_ = Duration{}; }
    }

    void action(TimePoint now) {
        if(running_) { total_ += now - start_; }
        running_ = !running_;
        start_   = now;
    }

    [[nodiscard]] std::uint32_t seconds(TimePoint now) const {
        auto const run = running_ ? total_ + (now - start_) : total_;
        return static_cast<std::uint32_t>(
          std::chrono::duration_cast<std::chrono::seconds>(run).count());
    }

    [[nodiscard]] Info info(TimePoint now) const {
        return {.state = static_cast<std::uint8_t>(running_ ? 1 : 0), .value = seconds(now)};
    }

    void draw(Scene&    scene,
              TimePoint now) const {
        auto const s = seconds(now);
        Patterns::dial(scene.frame, top, std::min<std::size_t>(s / 60U, Ring::size), Pixel::green);
        Ring::mix(scene.frame,
                  (top + (s % 60U) * Ring::size / 60U) % Ring::size,
                  running_ ? Pixel::blue : Pixel::white);
        scene.fade = Ktd::FadeRate::ms125;
    }

private:
    bool      running_{};
    Duration  total_{};
    TimePoint start_{};
};

/// Hot and cold: somewhere on the ring is the spot. Your light is blue when it is far, then
/// cyan, green, yellow - red next to it. Click where you think it is: a hit shows how many
/// tries it took, a miss flashes red and costs one.
template<typename Clock>
struct HotCold {
    using TimePoint = typename Clock::time_point;

    void enter(TimePoint now) {
        seed_ = static_cast<std::uint32_t>(now.time_since_epoch().count());
        next();
    }

    void turn(std::int32_t delta,
              TimePoint) {
        auto const n = static_cast<std::int32_t>(Ring::size);
        at_          = (((at_ + delta) % n) + n) % n;
    }

    void action(TimePoint now) {
        if(now < resultUntil_) { return; }
        ++tries_;
        hit_         = distance() == 0;
        shownTries_  = tries_;
        resultUntil_ = now + (hit_ ? 2200ms : 350ms);
        if(hit_) {
            ++found_;
            next();
        }
    }

    [[nodiscard]] Info info(TimePoint) const {
        return {.state = static_cast<std::uint8_t>(tries_), .value = found_};
    }

    void draw(Scene&    scene,
              TimePoint now) const {
        scene.fade = Ktd::FadeRate::ms63;
        if(now < resultUntil_) {
            if(hit_) {
                Patterns::dial(scene.frame,
                               0,
                               std::min<std::size_t>(shownTries_, Ring::size),
                               Pixel::green);
            } else {
                Ring::fill(scene.frame, Pixel::red);
            }
            return;
        }
        auto const d = distance();
        Ring::put(scene.frame,
                  static_cast<std::size_t>(at_),
                  d > 9   ? Pixel::blue
                  : d > 5 ? Pixel::cyan
                  : d > 3 ? Pixel::green
                  : d > 1 ? Pixel::yellow
                          : Pixel::red);
    }

private:
    void next() {
        seed_   = Patterns::hash(seed_, found_ + 77U);
        target_ = static_cast<std::int32_t>(seed_ % Ring::size);
        tries_  = 0;
    }

    [[nodiscard]] std::int32_t distance() const {
        auto const d = std::abs(at_ - target_);
        return std::min(d, static_cast<std::int32_t>(Ring::size) - d);
    }

    std::uint32_t seed_{};
    std::int32_t  target_{};
    std::int32_t  at_{};
    std::uint32_t tries_{};
    std::uint32_t shownTries_{};
    std::uint32_t found_{};
    bool          hit_{};
    TimePoint     resultUntil_{};
};

/// Collect: you are the blue light, the green one is to be fetched before its time is up - it
/// turns yellow when that is close. Every one fetched leaves less time for the next. Too late
/// shows the score in red; click starts over.
template<typename Clock>
struct Collect {
    using TimePoint = typename Clock::time_point;

    void enter(TimePoint now) {
        seed_  = static_cast<std::uint32_t>(now.time_since_epoch().count());
        score_ = 0;
        over_  = false;
        place(now);
    }

    void turn(std::int32_t delta,
              TimePoint    now) {
        if(over_) { return; }
        auto const n = static_cast<std::int32_t>(Ring::size);
        at_          = (((at_ + delta) % n) + n) % n;
        if(at_ == food_) {
            ++score_;
            place(now);
        }
    }

    void action(TimePoint now) {
        if(over_) { enter(now); }
    }

    [[nodiscard]] Info info(TimePoint) const {
        return {.state = static_cast<std::uint8_t>(over_ ? 1 : 0), .value = score_};
    }

    void draw(Scene&    scene,
              TimePoint now) {
        scene.fade = Ktd::FadeRate::ms63;
        if(!over_ && now >= deadline_) { over_ = true; }
        if(over_) {
            Patterns::dial(scene.frame,
                           0,
                           std::clamp<std::size_t>(score_, 1, Ring::size),
                           Pixel::red);
            return;
        }
        auto const urgent = deadline_ - now < allowed() / 3;
        Ring::put(scene.frame,
                  static_cast<std::size_t>(food_),
                  urgent ? Pixel::yellow : Pixel::green);
        Ring::put(scene.frame, static_cast<std::size_t>(at_), Pixel::blue);
    }

private:
    [[nodiscard]] std::chrono::milliseconds allowed() const {
        return std::chrono::milliseconds{
          std::max<std::int32_t>(900, 4500 - 250 * static_cast<std::int32_t>(score_))};
    }

    /// The next one: at least a quarter of the ring away.
    void place(TimePoint now) {
        seed_           = Patterns::hash(seed_, score_ + 5U);
        auto const away = static_cast<std::int32_t>(Ring::size / 4U + seed_ % (Ring::size / 2U));
        food_           = (at_ + away) % static_cast<std::int32_t>(Ring::size);
        deadline_       = now + allowed();
    }

    std::uint32_t seed_{};
    std::uint32_t score_{};
    std::int32_t  at_{};
    std::int32_t  food_{};
    bool          over_{};
    TimePoint     deadline_{};
};

/// Breathe along: the arc grows while you breathe in, stays while you hold, shrinks while you
/// breathe out. Turn for the rhythm: 4-4-4-4 (box), 4-7-8, 5-5 (even).
template<typename Clock>
struct Calm {
    using TimePoint = typename Clock::time_point;

    void enter(TimePoint now) { start_ = now; }

    void turn(std::int32_t delta,
              TimePoint    now) {
        rhythm_ = static_cast<std::uint8_t>((rhythm_ + (delta > 0 ? 1U : rhythms.size() - 1U))
                                            % rhythms.size());
        start_  = now;
    }

    void action(TimePoint now) { start_ = now; }

    [[nodiscard]] Info info(TimePoint) const { return {.state = rhythm_, .value = 0}; }

    void draw(Scene&    scene,
              TimePoint now) const {
        auto const& r     = rhythms[rhythm_];
        auto const  total = r[0] + r[1] + r[2] + r[3];
        auto const  t     = static_cast<std::uint32_t>(((now - start_) / 1ms) % (total * 1000U));
        scene.fade        = Ktd::FadeRate::ms125;
        scene.box         = {
          {80, 200, 255},
          { 0,   0,   0}
        };
        // where the first three phases end, in ms into the cycle
        auto const  end0  = r[0] * 1000U;
        auto const  end1  = end0 + (r[1] * 1000U);
        auto const  end2  = end1 + (r[2] * 1000U);
        std::size_t count = 0;
        if(t < end0) {
            count = t * Ring::size / (r[0] * 1000U) + 1U;
        } else if(t < end1) {
            count = Ring::size;
        } else if(t < end2) {
            count = Ring::size - (t - end1) * Ring::size / (r[2] * 1000U);
        }
        Patterns::dial(scene.frame, 0, count, Pixel::white);
    }

private:
    /// in, hold, out, hold - seconds
    static constexpr std::array<std::array<std::uint32_t, 4>, 3> rhythms{
      {{4, 4, 4, 4}, {4, 7, 8, 0}, {5, 0, 5, 0}}
    };

    std::uint8_t rhythm_{};
    TimePoint    start_{};
};

/// Sleep: turn for how long the lamp is to stay on - five minutes an LED, nothing for "stay
/// on" - and click. Ui goes back to the lamp and switches it off when the time is up.
template<typename Clock>
struct Sleep {
    using TimePoint = typename Clock::time_point;

    void enter(TimePoint) { confirmed_ = false; }

    void turn(std::int32_t delta,
              TimePoint) {
        steps_ = std::clamp<std::int32_t>(steps_ + delta, 0, static_cast<std::int32_t>(Ring::size));
    }

    void action(TimePoint now) {
        armed_     = steps_ != 0;
        at_        = now + steps_ * 5min;
        confirmed_ = true;
    }

    /// True once after the click: Ui leaves the app.
    [[nodiscard]] bool confirmed() { return std::exchange(confirmed_, false); }

    /// True once, when the time is up.
    [[nodiscard]] bool expired(TimePoint now) {
        if(armed_ && now >= at_) {
            armed_ = false;
            return true;
        }
        return false;
    }

    /// Whatever switched the ring on again has also called the sleep off.
    void cancel() { armed_ = false; }

    [[nodiscard]] Info info(TimePoint now) const {
        auto const left
          = armed_ ? std::chrono::duration_cast<std::chrono::minutes>(at_ - now).count() + 1 : 0;
        return {.state = static_cast<std::uint8_t>(armed_ ? 1 : 0),
                .value = static_cast<std::uint32_t>(armed_ ? left : steps_ * 5)};
    }

    void draw(Scene& scene,
              TimePoint) const {
        scene.fade = Ktd::FadeRate::ms63;
        if(steps_ == 0) {
            Ring::put(scene.frame, 0, Pixel::red);
        } else {
            Patterns::dial(scene.frame, 0, static_cast<std::size_t>(steps_), Pixel::magenta);
        }
    }

private:
    std::int32_t steps_{6};
    bool         armed_{};
    bool         confirmed_{};
    TimePoint    at_{};
};

/// Dimmer: the lamp goes on showing what it shows and the knob is its brightness, a level a
/// step, with no gauge over the picture - for judging the levels, and for a lamp that is
/// simply to be dimmed. Ui does the work (it owns the lamp); this is the place in the list.
template<typename Clock>
struct Dimmer {
    using TimePoint = typename Clock::time_point;

    void enter(TimePoint) {}

    void turn(std::int32_t,
              TimePoint) {}

    void action(TimePoint) {}

    [[nodiscard]] Info info(TimePoint) const { return {}; }

    void draw(Scene&,
              TimePoint) const {}
};

/// The ring as a knob for the computer. Turns and clicks are not acted on here but handed to
/// the remote control (Protocol::Input); the host says what the ring shows (Protocol::Gauge) -
/// the volume, say. Without a host it is a gauge that follows the knob.
template<typename Clock>
struct PcKnob {
    using TimePoint = typename Clock::time_point;

    struct Input {
        std::int32_t steps{};
        std::uint8_t clicks{};
    };

    void enter(TimePoint) {}

    void turn(std::int32_t delta,
              TimePoint) {
        pending_.steps += delta;
        level_ = static_cast<std::uint8_t>(std::clamp<std::int32_t>(level_ + delta * 4, 0, 255));
    }

    void action(TimePoint) { ++pending_.clicks; }

    /// What has happened since this was last asked.
    [[nodiscard]] Input take() { return std::exchange(pending_, Input{}); }

    void gauge(std::uint8_t level,
               std::uint8_t pixel) {
        level_ = level;
        pixel_ = static_cast<Pixel>(pixel & 0x7U);
    }

    [[nodiscard]] Info info(TimePoint) const { return {.state = 0, .value = level_}; }

    void draw(Scene& scene,
              TimePoint) const {
        scene.fade = Ktd::FadeRate::ms63;
        Patterns::dial(scene.frame,
                       0,
                       (level_ * Ring::size + 254U) / 255U,
                       pixel_ == Pixel::base ? Pixel::red : pixel_);
        if(level_ == 0) { Ring::put(scene.frame, 0, Pixel::red); }
    }

private:
    Input        pending_{};
    std::uint8_t level_{128};
    Pixel        pixel_{Pixel::green};
};

}   // namespace Apps
