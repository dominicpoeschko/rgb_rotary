#pragma once
#include "Animator.hpp"
#include "Apps.hpp"
//

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <utility>

/// One knob, one button, and what they mean:
///
///   turn              the lamp's current setting / whatever the app does with it
///   press + turn      brightness, anywhere
///   click             lamp: next setting (in `apps`: start the chosen one) / app: its action
///   double click      lamp: the favourite look and back / app: back to the lamp
///   long press        off, on
///
/// A click acts when the button comes up; a second one within DoubleClickTime makes the pair a
/// double click and the first one's step is taken back. The two games take the button going
/// down.
template<typename Clock>
struct Ui {
    using TimePoint = typename Clock::time_point;
    using Lamp      = Animator<Clock>;

    enum class App : std::uint8_t {
        lamp,
        spin,
        timer,
        watch,
        stopTheLight,
        simon,
        mood,
        decide,
        reaction,
        metronome,
        stopwatch,
        hotCold,
        collect,
        calm,
        sleep,
        pcKnob,
        dimmer
    };

    static constexpr std::array<std::string_view, 17> appNames{"lamp",
                                                               "spin",
                                                               "timer",
                                                               "clock",
                                                               "stop the light",
                                                               "simon",
                                                               "mood light",
                                                               "decide",
                                                               "reaction",
                                                               "metronome",
                                                               "stopwatch",
                                                               "hot and cold",
                                                               "collect",
                                                               "calm",
                                                               "sleep",
                                                               "pc knob",
                                                               "dimmer"};
    static_assert(appNames.size() == Lamp::appCount);

    static constexpr std::chrono::milliseconds doubleClickTime{280};

    /// What the input was taken for - for the log, which is main()'s business.
    enum class Gesture : std::uint8_t {
        none,
        turn,
        brightness,
        click,
        doubleClick,
        off,
        on,
        ignored,
        appStarted,
        appLeft,
        timerDone,
        home,
        remote,
        sleep,
        tooHot
    };

    static constexpr std::array<std::string_view, 15> gestureNames{"-",
                                                                   "turn",
                                                                   "press+turn: brightness",
                                                                   "click",
                                                                   "double click",
                                                                   "long press: off",
                                                                   "on",
                                                                   "ignored (ring is off)",
                                                                   "click: app started",
                                                                   "double click: app left",
                                                                   "timer done",
                                                                   "left alone: back to pattern",
                                                                   "remote control",
                                                                   "sleep: time is up, off",
                                                                   "drivers hot: dimmed a level"};

    /// The knob's acceleration, one curve per level of the lamp's `knob` setting: a detent that
    /// follows the one before within `within` counts `steps`. Level 0 has no curve - a detent
    /// is a step. With one edge a detent, turning by hand is 30 .. 100 ms a detent and a flick
    /// of the wrist gets under 10 ms.
    struct KnobStep {
        std::chrono::milliseconds within{};
        std::int32_t              steps{};
    };

    static constexpr std::array<std::array<KnobStep, 4>, Lamp::knobLevels> knobCurves{
      {
       {{}},
       {{{std::chrono::milliseconds{12}, 3}, {std::chrono::milliseconds{25}, 2}}},
       {{{std::chrono::milliseconds{8}, 8},
          {std::chrono::milliseconds{16}, 4},
          {std::chrono::milliseconds{30}, 2}}},
       {{{std::chrono::milliseconds{8}, 16},
          {std::chrono::milliseconds{16}, 8},
          {std::chrono::milliseconds{30}, 4},
          {std::chrono::milliseconds{50}, 2}}},
       }
    };

    /// What the LEDs may draw together, in µA. The ring can ask for 31 x 3 x 24 mA = 2.2 A, and
    /// the supply of this board cannot deliver that: it answers with a power-on reset. Seen on
    /// the bench: the full ring going red at brightness 15 (the "no favourite" flash), a step
    /// from a few mA to 744 mA, reset it every time - so the first guess of 800 mA was too
    /// much. A frame that would draw more has its currents scaled down to fit, so a few LEDs
    /// can still be as bright as the setting says and a full ring cannot take the supply down.
    static constexpr std::uint32_t currentBudget = 400'000;

    /// A change of brightness is walked a level at a time (how fast is the lamp's `ramp` setting), on the fastest fade.
    /// The part fades every channel exponentially from its old current to its new one, so on a
    /// jump - 15 to 0, say - the channels keep their OLD proportions for most of the fade while
    /// the brightness passes through levels whose white balance is quite another (red is cut to
    /// a quarter at the top and not at all at the bottom): seen on the ring as magenta going
    /// blue in mid-fade. Level by level every step is small and lands on its own balance.

    // ---- input ---------------------------------------------------------------------------

    /// The knob moved by `detents`, as counted: the acceleration is applied here. Spin always
    /// gets the steepest curve - being thrown is what it is for.
    /// Returns the steps it came to, for the log.
    std::int32_t turn(std::int32_t detents,
                      TimePoint    now) {
        auto const since   = now - lastDetent_;
        lastDetent_        = now;
        auto const   level = app_ == App::spin && !held_ ? Lamp::knobLevels - 1U : lamp_.knob();
        std::int32_t steps = 1;
        for(auto const& step : knobCurves[level]) {
            if(step.steps != 0 && since < step.within) {
                steps = step.steps;
                break;
            }
        }
        turnBy(detents * steps, now);
        return detents * steps;
    }

    /// Turned by `delta` steps, no acceleration: what the remote control sends.
    void turnBy(std::int32_t delta,
                TimePoint    now) {
        if(held_) {
            turnedWhileHeld_ = true;
            note(lamp_.on() ? Gesture::brightness : Gesture::ignored);
            lamp_.turnBrightness(delta, now);
            gaugeUntil_ = now + Lamp::overlayTime;
            return;
        }
        if(!lamp_.on()) {
            note(Gesture::ignored);
            return;
        }
        note(Gesture::turn);
        if(app_ == App::lamp) {
            lamp_.turn(delta, now);
        } else if(app_ == App::dimmer) {
            // a level a detent whatever the acceleration says: the point is to see each one
            lamp_.setBrightness(static_cast<std::size_t>(
              std::clamp<std::int32_t>(lamp_.brightness() + (delta > 0 ? 1 : -1),
                                       0,
                                       Palette::Brightness::levels - 1)));
        } else {
            withApp([&](auto& app) { app.turn(delta, now); });
        }
    }

    /// The button went down.
    void hit(TimePoint now) {
        held_            = true;
        turnedWhileHeld_ = false;
        if(!lamp_.on()) { return; }
        if(takesButtonDown()) {
            note(Gesture::click);
            withApp([&](auto& app) { app.action(now); });
        }
    }

    /// The button came up before it was a long press.
    void releaseShort(TimePoint now) {
        held_ = false;
        if(turnedWhileHeld_) { return; }
        if(!lamp_.on()) {
            wake();
            return;
        }
        // A click acts at once. If a second one follows within DoubleClickTime the two were a
        // double click: the lamp takes the first one's step back, an app is simply left.
        if(clickPending_ && now - clickAt_ < doubleClickTime) {
            clickPending_ = false;
            if(app_ == App::lamp && clickWasInLamp_) {
                lamp_.unpress();
                lamp_.doubleClick(now);
                note(Gesture::doubleClick);
            } else if(app_ != App::lamp) {
                leave();
            }
        } else {
            clickPending_   = true;
            clickAt_        = now;
            clickWasInLamp_ = app_ == App::lamp;
            click(now);
        }
    }

    void longPress() {
        if(turnedWhileHeld_) { return; }
        if(lamp_.on()) {
            lamp_.hold();
            note(Gesture::off);
        } else {
            wake();
        }
    }

    void releaseLong() { held_ = false; }

    // ---- the same from the remote control ------------------------------------------------------

    void remoteClick(TimePoint now) {
        if(!lamp_.on()) {
            wake();
        } else if(takesButtonDown()) {
            note(Gesture::click);
            withApp([&](auto& app) { app.action(now); });
        } else {
            click(now);
        }
    }

    void remoteDoubleClick(TimePoint now) {
        if(!lamp_.on()) { return; }
        if(app_ == App::lamp) {
            lamp_.doubleClick(now);
            note(Gesture::doubleClick);
        } else {
            leave();
        }
    }

    void remoteBrightness(std::int32_t delta,
                          TimePoint    now) {
        note(Gesture::brightness);
        lamp_.turnBrightness(delta, now);
        gaugeUntil_ = now + Lamp::overlayTime;
    }

    /// App 0 is the lamp.
    void remoteApp(std::size_t app,
                   TimePoint   now) {
        if(app >= appNames.size() || !lamp_.on()) { return; }
        if(app == 0) {
            if(app_ != App::lamp) { leave(); }
        } else {
            lamp_.resume();
            enter(static_cast<App>(app), now);
        }
    }

    /// Something was set directly.
    void remoteChanged() { note(Gesture::remote); }

    // ---- time ----------------------------------------------------------------------------

    void tick(TimePoint now,
              bool      wireIdle) {
        if(sleep_.expired(now) && lamp_.on()) {
            lamp_.hold();
            note(Gesture::sleep);
        }
        if(app_ == App::sleep && sleep_.confirmed()) { leave(); }
        if(timer_.expired(now)) {
            note(Gesture::timerDone);
            if(app_ != App::timer) {
                lamp_.resume();
                app_ = App::timer;
            }
        }

        lamp_.tick(now, wireIdle);

        if(rampLevel_ != lamp_.brightness() && now >= rampNext_) {
            rampLevel_ = static_cast<std::uint8_t>(
              rampLevel_ < lamp_.brightness() ? rampLevel_ + 1 : rampLevel_ - 1);
            rampNext_ = now + lamp_.rampStep();
            // the fast fade stays on until the last step has settled: three time constants of 31 ms
            rampUntil_ = now + lamp_.rampStep() + std::chrono::milliseconds{100};
        }
        ramping_ = now < rampUntil_;
        if(lamp_.wentHome() && app_ == App::lamp) { note(Gesture::home); }
        if(showsLamp()) {
            limit(lamp_.frame(), [&](std::size_t chip) { return lamp_.box(chip); });
            return;
        }

        scene_ = {};
        if(now < gaugeUntil_) {
            // the lamp has drawn the brightness gauge; show that rather than the app
            scene_.frame = lamp_.frame();
            scene_.fade  = lamp_.fade();
        } else {
            withApp([&](auto& app) { app.draw(scene_, now); });
        }
        limit(scene_.frame, [&](std::size_t) { return scene_.box; });
    }

    // ---- what the drivers are told ---------------------------------------------------------

    [[nodiscard]] Ring::Frame const& frame() const {
        return showsLamp() ? lamp_.frame() : scene_.frame;
    }

    [[nodiscard]] Ktd::Colour::Value const& slots(std::size_t chip) const { return slots_[chip]; }

    /// What the ring draws as it is being shown, in µA, after the budget has been applied.
    [[nodiscard]] std::uint32_t current() const { return current_; }

    /// CONTROL (02h): EN_MODE 7:6, BE_EN 5 (off), CE_TEMP 4:3, FADE_RATE 2:0. Off is the global
    /// off request: every LED fades to zero at the fade rate, then the part shuts down.
    [[nodiscard]] std::uint8_t control() const {
        auto const mode = lamp_.on() ? shown_.mode() : Ktd::Mode::globalOff;
        // while the brightness is being walked, the fastest rate: the walk is the fade
        auto const fade = ramping_ ? Ktd::FadeRate::ms31 : showsLamp() ? lamp_.fade() : scene_.fade;
        return static_cast<std::uint8_t>((std::to_underlying(mode) << 6U)
                                         | (std::to_underlying(Ktd::CoolExtend::c90) << 3U)
                                         | std::to_underlying(fade));
    }

    // ---- the rest ------------------------------------------------------------------------------

    [[nodiscard]] Lamp& lamp() { return lamp_; }

    [[nodiscard]] Lamp const& lamp() const { return lamp_; }

    [[nodiscard]] std::string_view app() const { return appNames[std::to_underlying(app_)]; }

    [[nodiscard]] Apps::Timer<Clock> const& timer() const { return timer_; }

    [[nodiscard]] Apps::Watch<Clock> const& watch() const { return watch_; }

    [[nodiscard]] Apps::StopTheLight<Clock> const& stopTheLight() const { return stop_; }

    [[nodiscard]] Apps::Simon<Clock> const& simon() const { return simon_; }

    /// What has happened since this was last asked, or Gesture::none.
    [[nodiscard]] Gesture gesture() { return std::exchange(gesture_, Gesture::none); }

    [[nodiscard]] static std::string_view name(Gesture g) {
        return gestureNames[std::to_underlying(g)];
    }

    [[nodiscard]] App active() const { return app_; }

    /// What the app that is up says about itself; nothing for the lamp.
    [[nodiscard]] Apps::Info appInfo(TimePoint now) {
        Apps::Info info{};
        withApp([&](auto& app) { info = app.info(now); });
        return info;
    }

    [[nodiscard]] Apps::PcKnob<Clock>& pcKnob() { return pcKnob_; }

    /// A driver has been hot for a while (main() decides that): one brightness level down.
    /// False when it is as dim as it gets.
    bool dimForHeat(TimePoint now) {
        if(!lamp_.on() || lamp_.brightness() == 0) { return false; }
        lamp_.turnBrightness(-1, now);
        note(Gesture::tooHot);
        return true;
    }

    /// A driver is in thermal shutdown or under-voltage: off.
    void shutDown() {
        if(lamp_.on()) {
            lamp_.hold();
            note(Gesture::off);
        }
    }

    [[nodiscard]] bool buttonHeld() const { return held_; }

private:
    void note(Gesture g) { gesture_ = g; }

    /// `f` with the app that is up; nothing for the lamp, which is not one of them.
    void withApp(auto&& f) {
        switch(app_) {
        case App::lamp:         break;
        case App::spin:         f(spin_); break;
        case App::timer:        f(timer_); break;
        case App::watch:        f(watch_); break;
        case App::stopTheLight: f(stop_); break;
        case App::simon:        f(simon_); break;
        case App::mood:         f(mood_); break;
        case App::decide:       f(decide_); break;
        case App::reaction:     f(reaction_); break;
        case App::metronome:    f(metronome_); break;
        case App::stopwatch:    f(stopwatch_); break;
        case App::hotCold:      f(hotCold_); break;
        case App::collect:      f(collect_); break;
        case App::calm:         f(calm_); break;
        case App::sleep:        f(sleep_); break;
        case App::pcKnob:       f(pcKnob_); break;
        case App::dimmer:       f(dimmer_); break;
        }
    }

    /// The games where a press is timed: they take the button going down, not coming up.
    [[nodiscard]] bool takesButtonDown() const {
        return app_ == App::stopTheLight || app_ == App::simon || app_ == App::reaction;
    }

    /// On again, by hand: that also calls off a sleep that was set.
    void wake() {
        lamp_.hold();
        sleep_.cancel();
        note(Gesture::on);
    }

    [[nodiscard]] bool showsLamp() const {
        return app_ == App::lamp || app_ == App::dimmer || !lamp_.on();
    }

    /// What `frame` draws with `slots` on driver `chip`, in current codes: for every enabled
    /// module the three channels, each from the slot its select bit names (ISELxx: bit 3
    /// enable, bits 2:0 set for IxxxSET1). A Colour::Value is R G B of slot 0, then of slot 1.
    [[nodiscard]] static std::uint32_t codes(Ring::Frame const&        frame,
                                             std::size_t               chip,
                                             Ktd::Colour::Value const& slots) {
        std::uint32_t sum = 0;
        for(std::size_t module = 0; module < Ktd::leds; ++module) {
            auto const nibble
              = (static_cast<unsigned>(frame[chip][module / 2U]) >> (module % 2U == 0 ? 4U : 0U))
              & 0xFU;
            if((nibble & 0x8U) == 0) { continue; }
            for(std::size_t channel = 0; channel < 3; ++channel) {
                auto const slot1 = (nibble & (0x4U >> channel)) != 0;
                sum += slots[channel + (slot1 ? 3U : 0U)];
            }
        }
        return sum;
    }

    /// slots_ for `frame` with the box `boxOf(chip)` on each driver, inside CurrentBudget.
    ///
    /// What the frame would draw at full scale is worked out first; if that is over the budget,
    /// the fraction that fits becomes the brightness scale's ceiling (Palette::Brightness), so
    /// the top level is "as bright as this frame may be" and the levels below stay sixteen
    /// distinct steps. Clipping each level on its own made the upper ones all look the same.
    void limit(Ring::Frame const& frame,
               auto&&             boxOf) {
        // what `frame` draws at brightness `b`, in µA: a code is 125 µA, and a sixteenth of
        // that in night mode (data sheet, ISET registers and "Night Mode")
        auto const drawn = [&](Palette::Brightness const& b) {
            std::uint32_t sum = 0;
            for(std::size_t chip = 0; chip < Ring::chips; ++chip) {
                sum += codes(frame, chip, lamp_.slotsFor(boxOf(chip), chip, b));
            }
            return std::uint64_t{sum} * (b.night() ? 125U / 16U + 1U : 125U);
        };

        // The ceiling is worked out at the TOP level, whatever level is set, so that it is the
        // same for all sixteen. Twice: the white balance gives red more the lower the current,
        // so a frame scaled down draws a little more than its share of what it drew at full
        // scale.
        Palette::Brightness top{.level = Palette::Brightness::levels - 1};
        for(int pass = 0; pass < 2; ++pass) {
            if(auto const now = drawn(top); now > currentBudget) {
                top.ceiling
                  = static_cast<std::uint32_t>(std::uint64_t{top.ceiling} * currentBudget / now);
            }
        }

        shown_ = {.level = rampLevel_, .ceiling = top.ceiling};
        for(std::size_t chip = 0; chip < Ring::chips; ++chip) {
            slots_[chip] = lamp_.slotsFor(boxOf(chip), chip, shown_);
        }
        current_ = static_cast<std::uint32_t>(drawn(shown_));
    }

    void click(TimePoint now) {
        note(Gesture::click);
        if(app_ == App::lamp) {
            if(lamp_.editing() == Lamp::Edit::apps && lamp_.app() != 0) {
                enter(static_cast<App>(lamp_.app()), now);
            } else {
                lamp_.press(now);
            }
        } else if(!takesButtonDown()) {
            withApp([&](auto& app) { app.action(now); });
        }
    }

    void enter(App       app,
               TimePoint now) {
        app_ = app;
        note(Gesture::appStarted);
        withApp([&](auto& entered) { entered.enter(now); });
    }

    void leave() {
        app_ = App::lamp;
        note(Gesture::appLeft);
        lamp_.resume();
    }

    Lamp                      lamp_{};
    Apps::Spin<Clock>         spin_{};
    Apps::Timer<Clock>        timer_{};
    Apps::Watch<Clock>        watch_{};
    Apps::StopTheLight<Clock> stop_{};
    Apps::Simon<Clock>        simon_{};
    Apps::Mood<Clock>         mood_{};
    Apps::Decide<Clock>       decide_{};
    Apps::Reaction<Clock>     reaction_{};
    Apps::Metronome<Clock>    metronome_{};
    Apps::Stopwatch<Clock>    stopwatch_{};
    Apps::HotCold<Clock>      hotCold_{};
    Apps::Collect<Clock>      collect_{};
    Apps::Calm<Clock>         calm_{};
    Apps::Sleep<Clock>        sleep_{};
    Apps::PcKnob<Clock>       pcKnob_{};
    Apps::Dimmer<Clock>       dimmer_{};

    App       app_{};
    bool      held_{};
    bool      turnedWhileHeld_{};
    bool      clickPending_{};
    bool      clickWasInLamp_{};
    Gesture   gesture_{};
    TimePoint clickAt_{};
    TimePoint lastDetent_{};
    TimePoint gaugeUntil_{};

    std::uint32_t       current_{};
    std::uint8_t        rampLevel_{};   ///< the level on the ring, on its way to the one set
    bool                ramping_{};
    TimePoint           rampNext_{};
    TimePoint           rampUntil_{};
    Palette::Brightness shown_{};   ///< the level, and the ceiling of this frame
    Apps::Scene         scene_{};
    std::array<Ktd::Colour::Value, Ring::chips> slots_{};
};
