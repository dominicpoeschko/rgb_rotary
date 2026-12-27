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

/// The lamp: what the ring is showing and what the encoder is changing. Owns the two counters
/// the patterns are functions of, and turns them plus the settings into the three things a
/// driver is told: its select block, its colour slots and its fade rate.
///
/// Nothing in here touches hardware - Ui hands in the time, the input and whether the last
/// frame has left, and takes the answers to the three drivers.
template<typename Clock>
struct Animator {
    using TimePoint = typename Clock::time_point;

    /// What turning the encoder changes; a short press moves on to the next. `apps` is the way
    /// out of the lamp: turn to choose one, press to start it (Ui does that part).
    enum class Edit : std::uint8_t {
        pattern,
        palette,
        speed,
        autoCycle,
        knob,
        link,
        favourite,
        apps
    };

    static constexpr std::array<std::string_view, 8>
      editNames{"pattern", "palette", "speed", "auto", "knob", "link", "favourite", "apps"};

    /// A change of brightness is walked a level at a time (see Ui::tick for why); this is how
    /// long each level lasts, fastest first. Set from the remote control only.
    static constexpr std::array<std::chrono::milliseconds, 5> rampSteps{
      std::chrono::milliseconds{5},
      std::chrono::milliseconds{10},
      std::chrono::milliseconds{20},
      std::chrono::milliseconds{40},
      std::chrono::milliseconds{80}};
    static constexpr std::uint8_t defaultRamp = 1;

    /// How the knob accelerates: 0 is not at all - one detent, one step - and the higher, the
    /// sooner and the harder a quick turn counts for more. The curves are Ui's.
    static constexpr std::uint8_t knobLevels  = 4;
    static constexpr std::uint8_t defaultKnob = 2;

    /// The step period in sixteenths of the pattern's own, slowest first. The speed setting is
    /// signed: -8 .. -1 run the pattern backwards, 0 holds it still, 1 .. 8 forwards.
    static constexpr std::array<std::uint8_t, 8> speedSixteenths{64, 48, 32, 24, 16, 12, 8, 6};
    static constexpr std::int8_t                 maxSpeed     = speedSixteenths.size();
    static constexpr std::int8_t                 defaultSpeed = 5;
    static_assert(speedSixteenths[defaultSpeed - 1] == 16);

    /// Auto cycle: on to the next pattern after this long; 0 is off.
    static constexpr std::array<std::chrono::seconds, 5> autoPeriods{std::chrono::seconds{0},
                                                                     std::chrono::seconds{10},
                                                                     std::chrono::seconds{30},
                                                                     std::chrono::seconds{120},
                                                                     std::chrono::seconds{600}};

    /// How long the ring shows which setting a press selected, or the value a turn set.
    static constexpr std::chrono::milliseconds overlayTime{800};

    /// Left alone for this long, the lamp goes back to editing the pattern: whoever walks up
    /// to it and turns the knob gets the next pattern, not whatever was being set last week.
    static constexpr std::chrono::seconds homeTime{15};

    /// A press shows which setting is next as one eighth of the ring, in that setting's own
    /// place and colour - the same picture the apps menu uses, so there is one thing to learn.
    static constexpr std::array<Ring::Pixel, 8> editColours{
      Ring::Pixel::white,
      Ring::Pixel::magenta,
      Ring::Pixel::green,
      Ring::Pixel::cyan,
      Ring::Pixel::red,
      Ring::Pixel::magenta,   // link: it is about the palette
      Ring::Pixel::yellow,
      Ring::Pixel::blue};

    /// A moving palette is recomputed this often; the chip's fade fills in between.
    static constexpr std::chrono::milliseconds slotPeriod{32};

    /// Where the counters start: far from zero so that running backwards does not wrap, and a
    /// multiple of the patterns' cycle lengths (31, 40, 25, 10, 8, 3) so that it looks like zero.
    static constexpr std::uint32_t stepOrigin = 31U * 40U * 1'500'000U;

    /// A look, as the favourite keeps it.
    struct Look {
        std::uint8_t pattern{};
        std::uint8_t palette{};
        std::int8_t  speed{defaultSpeed};

        [[nodiscard]] constexpr bool operator==(Look const&) const = default;
    };

    /// Everything that is kept over a power cycle.
    struct Saved {
        Look             look{};
        std::uint8_t     brightness{Palette::Brightness{}.level};
        std::uint8_t     autoLevel{};
        bool             favouriteSet{};
        Look             favourite{};
        std::uint8_t     knob{defaultKnob};
        bool             link{};
        Palette::Balance balance{};
        std::uint8_t     ramp{defaultRamp};

        [[nodiscard]] constexpr bool operator==(Saved const&) const = default;
    };

    // ---- input ---------------------------------------------------------------------------

    /// The encoder moved by `delta` detents.
    void turn(std::int32_t delta,
              TimePoint    now) {
        if(delta == 0 || !on_) { return; }
        lastInput_    = now;
        overlayUntil_ = TimePoint{};
        switch(edit_) {
        case Edit::pattern: selectPattern(delta, now); break;
        case Edit::palette:
            look_.palette = wrapped(look_.palette, delta, Palette::all.size());
            break;
        case Edit::speed:
            look_.speed = static_cast<std::int8_t>(
              std::clamp<std::int32_t>(look_.speed + delta, -maxSpeed, maxSpeed));
            if(look_.speed == 0) {
                show(now, {0, 1, Ring::Pixel::white});
            } else {
                auto const count = static_cast<std::size_t>(std::abs(look_.speed))
                                 * (Ring::size / 2) / static_cast<std::size_t>(maxSpeed);
                show(now,
                     look_.speed > 0 ? Overlay{0, count, Ring::Pixel::green}
                                     : Overlay{Ring::size - count, count, Ring::Pixel::red});
            }
            break;
        case Edit::autoCycle:
            autoLevel_ = clamped(autoLevel_, delta, autoPeriods.size());
            autoNext_  = now + autoPeriods[autoLevel_];
            show(now,
                 autoLevel_ == 0 ? Overlay{0, 1, Ring::Pixel::red}
                                 : Overlay{0,
                                           autoLevel_ * Ring::size / (autoPeriods.size() - 1),
                                           Ring::Pixel::cyan});
            break;
        case Edit::knob:
            knob_ = clamped(knob_, delta > 0 ? 1 : -1, knobLevels);
            showKnob(now);
            break;
        case Edit::link:
            link_ = delta > 0;
            // linked: half the ring in the palette's colour; independent: one red LED
            show(now,
                 link_ ? Overlay{0, Ring::size / 2, Ring::Pixel::magenta}
                       : Overlay{0, 1, Ring::Pixel::red});
            break;
        case Edit::favourite:
            favouriteSet_ = delta > 0;
            favourite_    = look_;
            show(now, {0, Ring::size, favouriteSet_ ? Ring::Pixel::green : Ring::Pixel::red});
            break;
        case Edit::apps:
            app_ = wrapped(app_, delta > 0 ? 1 : -1, appCount);
            showApps();
            break;
        }
        dirty_      = true;
        slotsDirty_ = true;
    }

    /// Turned with the button held down: brightness, whatever is being edited.
    void turnBrightness(std::int32_t delta,
                        TimePoint    now) {
        if(delta == 0 || !on_) { return; }
        lastInput_        = now;
        brightness_.level = clamped(brightness_.level, delta, Palette::Brightness::levels);
        show(now,
             {0,
              (brightness_.level + 1U) * Ring::size / Palette::Brightness::levels,
              Ring::Pixel::white});
        slotsDirty_ = true;
    }

    /// Short press: on to the next setting, and show which for a moment.
    void press(TimePoint now) {
        if(!on_) {
            hold();
            return;
        }
        lastInput_ = now;
        edit_      = static_cast<Edit>((std::to_underlying(edit_) + 1U) % editNames.size());
        if(edit_ == Edit::apps) {
            app_ = 0;
            showApps();
        } else {
            auto const index = std::to_underlying(edit_);
            show(now,
                 {index * Ring::size / editNames.size(),
                  Ring::size / editNames.size(),
                  editColours[index]});
        }
    }

    /// The press just before turned out to be the first half of a double click: back to the
    /// setting it left, without showing anything.
    void unpress() {
        if(!on_) { return; }
        edit_         = static_cast<Edit>((std::to_underlying(edit_) + editNames.size() - 1U)
                                          % editNames.size());
        overlayUntil_ = TimePoint{};
        dirty_        = true;
        slotsDirty_   = true;
    }

    /// Double click: to the favourite look, and from there back to where it was.
    void doubleClick(TimePoint now) {
        if(!on_) { return; }
        lastInput_ = now;
        if(!favouriteSet_) {
            show(now, {0, Ring::size, Ring::Pixel::red});
            return;
        }
        if(look_ == favourite_ && beforeFavouriteSet_) {
            apply(beforeFavourite_, now);
        } else if(look_ != favourite_) {
            beforeFavourite_    = look_;
            beforeFavouriteSet_ = true;
            apply(favourite_, now);
        }
    }

    /// Long press: the ring off, or on again.
    void hold() {
        on_           = !on_;
        overlayUntil_ = TimePoint{};
        dirty_        = true;
    }

    /// Back from an app: the lamp starts at its first setting again.
    void resume() {
        edit_         = Edit::pattern;
        app_          = 0;
        overlayUntil_ = TimePoint{};
        dirty_        = true;
        slotsDirty_   = true;
    }

    /// The number of things the `apps` setting chooses among; 0 is the lamp itself.
    static constexpr std::size_t appCount = 17;

    // ---- time ----------------------------------------------------------------------------

    /// Once per main-loop turn. `wireIdle`: every driver has been sent the last frame, so a
    /// per-frame pattern may move on - that is what keeps the three drivers on the same frame
    /// and makes such a pattern run at the speed of the wire rather than of the loop.
    void tick(TimePoint now,
              bool      wireIdle) {
        if(!started_) {
            started_   = true;
            lastInput_ = now;
            start_     = now;
            next_      = now;
            autoNext_  = now + autoPeriods[autoLevel_];
        }

        if(now >= next_) {
            if(look_.speed > 0) { ++step_; }
            if(look_.speed < 0) { --step_; }
            // no catching up after a stall: one step, then a full period
            next_ = std::max(next_ + period(), now);
            if(look_.speed != 0) { dirty_ = true; }
        }
        if(wireIdle && pattern().perFrame && !overlay_ && look_.speed != 0) {
            ++phase_;
            dirty_ = true;
        }
        if(edit_ != Edit::pattern && on_ && now - lastInput_ > homeTime) {
            resume();
            wentHome_ = true;
        }
        if(autoLevel_ != 0 && now >= autoNext_ && on_ && edit_ != Edit::apps) {
            selectPattern(1, now);
            slotsDirty_ = true;
        }
        if(overlay_ != (now < overlayUntil_)) {
            overlay_    = !overlay_;
            dirty_      = true;
            slotsDirty_ = true;
        }

        if(dirty_) {
            dirty_ = false;
            draw();
        }

        if(slotsDirty_ || (Palette::moves(palette()) && now >= slotsNext_)) {
            slotsDirty_ = false;
            slotsNext_  = now + slotPeriod;
            auto const ms
              = std::chrono::duration_cast<std::chrono::milliseconds>(now - start_).count();
            for(std::size_t chip = 0; chip < Ring::chips; ++chip) {
                // the overlay is read against white-on-black, whatever the palette
                auto const box = overlay_
                                 ? Palette::all[0].box
                                 : Palette::box(palette(), chip, static_cast<std::uint32_t>(ms));
                boxes_[chip]   = box;
                slots_[chip]   = slotsFor(box, chip);
            }
        }
    }

    // ---- what the drivers are told ---------------------------------------------------------

    [[nodiscard]] Ring::Frame const& frame() const { return out_.frame; }

    [[nodiscard]] Ktd::Colour::Value const& slots(std::size_t chip) const { return slots_[chip]; }

    [[nodiscard]] Ktd::FadeRate fade() const { return out_.fade; }

    /// `box` as current codes for driver `chip`: brightness, gamma and - for a driver that says
    /// it is hot - the tint. Ui uses it for the apps, so that they dim and warn the same way.
    [[nodiscard]] Ktd::Colour::Value slotsFor(Palette::Box const& box,
                                              std::size_t         chip) const {
        return slotsFor(box, chip, brightness_);
    }

    /// The same at another brightness: Ui asks for the top level to see what a frame would draw.
    [[nodiscard]] Ktd::Colour::Value slotsFor(Palette::Box const&        box,
                                              std::size_t                chip,
                                              Palette::Brightness const& brightness) const {
        return brightness.slots(
          balance_.at(brightness.gain())(hot_[chip] ? Palette::hot(box) : box));
    }

    /// The box driver `chip` is showing (the overlay's, while one is up).
    [[nodiscard]] Palette::Box const& box(std::size_t chip) const { return boxes_[chip]; }

    /// Driver `chip` reports its die over the CE_TEMP threshold: its third of the ring goes red.
    void setHot(std::size_t chip,
                bool        hot) {
        if(hot_[chip] != hot) {
            hot_[chip]  = hot;
            slotsDirty_ = true;
        }
    }

    [[nodiscard]] Palette::Brightness const& brightnessSetting() const { return brightness_; }

    // ---- keeping it over a power cycle -------------------------------------------------------

    [[nodiscard]] Saved saved() const {
        return {.look         = look_,
                .brightness   = brightness_.level,
                .autoLevel    = autoLevel_,
                .favouriteSet = favouriteSet_,
                .favourite    = favourite_,
                .knob         = knob_,
                .link         = link_,
                .balance      = balance_,
                .ramp         = ramp_};
    }

    /// Takes what is in range and leaves the rest at its default: the store may be from a
    /// firmware with other patterns.
    void restore(Saved const& s) {
        auto const valid = [](Look const& l) {
            return l.pattern < Patterns::all.size() && l.palette < Palette::all.size()
                && l.speed >= -maxSpeed && l.speed <= maxSpeed;
        };
        if(valid(s.look)) { look_ = s.look; }
        if(s.brightness < Palette::Brightness::levels) { brightness_.level = s.brightness; }
        if(s.autoLevel < autoPeriods.size()) { autoLevel_ = s.autoLevel; }
        if(s.knob < knobLevels) { knob_ = s.knob; }
        link_    = s.link;
        balance_ = s.balance;
        if(s.ramp < rampSteps.size()) { ramp_ = s.ramp; }
        if(s.favouriteSet && valid(s.favourite)) {
            favouriteSet_ = true;
            favourite_    = s.favourite;
        }
        dirty_      = true;
        slotsDirty_ = true;
    }

    // ---- for the log, and for Ui ---------------------------------------------------------------

    [[nodiscard]] Patterns::Description const& pattern() const {
        return Patterns::all[look_.pattern];
    }

    [[nodiscard]] Palette::Description const& palette() const {
        return Palette::all[look_.palette];
    }

    [[nodiscard]] std::string_view edit() const { return editNames[std::to_underlying(edit_)]; }

    [[nodiscard]] Edit editing() const { return edit_; }

    /// True once after HomeTime has taken the lamp back to editing the pattern.
    [[nodiscard]] bool wentHome() { return std::exchange(wentHome_, false); }

    /// What the `apps` setting points at: 0 for the lamp, otherwise the app to start.
    [[nodiscard]] std::uint8_t app() const { return app_; }

    [[nodiscard]] std::int8_t speed() const { return look_.speed; }

    [[nodiscard]] std::uint8_t brightness() const { return brightness_.level; }

    [[nodiscard]] std::uint8_t autoLevel() const { return autoLevel_; }

    [[nodiscard]] std::uint8_t knob() const { return knob_; }

    [[nodiscard]] bool favouriteSet() const { return favouriteSet_; }

    /// Choosing a pattern also selects the palette it was made for.
    [[nodiscard]] bool link() const { return link_; }

    [[nodiscard]] std::uint8_t patternIndex() const { return look_.pattern; }

    [[nodiscard]] std::uint8_t paletteIndex() const { return look_.palette; }

    [[nodiscard]] bool on() const { return on_; }

    // ---- set directly, for the remote control: no overlays, out-of-range values ignored ----

    void setPattern(std::size_t index,
                    TimePoint   now) {
        if(index >= Patterns::all.size()) { return; }
        look_.pattern = static_cast<std::uint8_t>(index);
        if(link_) { look_.palette = std::to_underlying(pattern().palette); }
        restart(now);
        slotsDirty_ = true;
    }

    void setPalette(std::size_t index) {
        if(index >= Palette::all.size()) { return; }
        look_.palette = static_cast<std::uint8_t>(index);
        slotsDirty_   = true;
    }

    void setSpeed(std::int32_t speed) {
        if(speed < -maxSpeed || speed > maxSpeed) { return; }
        look_.speed = static_cast<std::int8_t>(speed);
    }

    void setBrightness(std::size_t level) {
        if(level >= Palette::Brightness::levels) { return; }
        brightness_.level = static_cast<std::uint8_t>(level);
        slotsDirty_       = true;
    }

    void setAuto(std::size_t level,
                 TimePoint   now) {
        if(level >= autoPeriods.size()) { return; }
        autoLevel_ = static_cast<std::uint8_t>(level);
        autoNext_  = now + autoPeriods[autoLevel_];
    }

    void setKnob(std::size_t level) {
        if(level < knobLevels) { knob_ = static_cast<std::uint8_t>(level); }
    }

    void setLink(bool link) { link_ = link; }

    void setRamp(std::size_t ramp) {
        if(ramp < rampSteps.size()) { ramp_ = static_cast<std::uint8_t>(ramp); }
    }

    /// How long a brightness level lasts while a change of brightness is being walked (Ui).
    [[nodiscard]] std::chrono::milliseconds rampStep() const { return rampSteps[ramp_]; }

    [[nodiscard]] std::uint8_t ramp() const { return ramp_; }

    void setBalance(Palette::Balance const& balance) {
        balance_    = balance;
        slotsDirty_ = true;
    }

    [[nodiscard]] Palette::Balance const& balance() const { return balance_; }

    void setFavourite(bool keep) {
        favouriteSet_ = keep;
        favourite_    = look_;
    }

    void setOn(bool on) {
        if(on != on_) { hold(); }
    }

private:
    /// What is shown instead of the pattern for a moment: `count` LEDs from `first` on.
    struct Overlay {
        std::size_t first{};
        std::size_t count{};
        Ring::Pixel pixel{};
    };

    [[nodiscard]] static std::uint8_t wrapped(std::uint8_t value,
                                              std::int32_t delta,
                                              std::size_t  size) {
        auto const n = static_cast<std::int32_t>(size);
        return static_cast<std::uint8_t>(((value + delta) % n + n) % n);
    }

    [[nodiscard]] static std::uint8_t clamped(std::uint8_t value,
                                              std::int32_t delta,
                                              std::size_t  size) {
        return static_cast<std::uint8_t>(
          std::clamp<std::int32_t>(value + delta, 0, static_cast<std::int32_t>(size) - 1));
    }

    [[nodiscard]] typename Clock::duration period() const {
        auto const index
          = look_.speed == 0 ? 0U : static_cast<unsigned>(std::abs(look_.speed)) - 1U;
        return std::chrono::duration_cast<typename Clock::duration>(pattern().period
                                                                    * speedSixteenths[index] / 16);
    }

    void show(TimePoint      now,
              Overlay const& what) {
        shown_        = what;
        overlayUntil_ = now + overlayTime;
        // an overlay that is already up has to be drawn again, tick() only sees it come and go
        dirty_      = true;
        slotsDirty_ = true;
    }

    /// The knob setting: as many quarters of the ring as the level, one red LED for "off".
    void showKnob(TimePoint now) {
        show(now,
             knob_ == 0 ? Overlay{0, 1, Ring::Pixel::red}
                        : Overlay{0, knob_ * Ring::size / (knobLevels - 1U), Ring::Pixel::yellow});
    }

    /// The apps menu stays up until it is left: one arc per choice, the chosen one lit.
    void showApps() {
        // two LEDs a choice: with sixteen of them an arc each would be one LED
        shown_
          = {app_ * Ring::size / appCount,
             std::max<std::size_t>(Ring::size / appCount, 2),
             app_ == 0 ? Ring::Pixel::white : Ring::hueOrder[(app_ - 1U) % Ring::hueOrder.size()]};
        overlayUntil_ = TimePoint::max();
        dirty_        = true;
        slotsDirty_   = true;
    }

    /// With the `link` setting on, choosing a pattern also selects the palette it was made for
    /// (Patterns::Description::palette); off, pattern and palette are two settings.
    void selectPattern(std::int32_t delta,
                       TimePoint    now) {
        look_.pattern = wrapped(look_.pattern, delta, Patterns::all.size());
        if(link_) { look_.palette = std::to_underlying(pattern().palette); }
        restart(now);
    }

    void apply(Look const& look,
               TimePoint   now) {
        look_ = look;
        restart(now);
        slotsDirty_ = true;
    }

    void restart(TimePoint now) {
        step_     = stepOrigin;
        phase_    = 0;
        autoNext_ = now + autoPeriods[autoLevel_];
        dirty_    = true;
    }

    void draw() {
        if(!on_) {
            out_ = {.frame = {}, .fade = Ktd::FadeRate::ms500};
        } else if(overlay_) {
            out_ = {.frame = {}, .fade = Ktd::FadeRate::ms63};
            Patterns::dial(out_.frame, shown_.first, shown_.count, shown_.pixel);
        } else {
            out_ = Patterns::draw(pattern(), {.step = step_, .phase = phase_});
        }
    }

    Look                look_{.pattern = 0,
                              .palette = std::to_underlying(Patterns::all[0].palette),
                              .speed   = defaultSpeed};
    Palette::Brightness brightness_{};
    std::uint8_t        autoLevel_{};
    std::uint8_t        knob_{defaultKnob};
    bool                link_{};
    std::uint8_t        ramp_{defaultRamp};
    Palette::Balance    balance_{};
    bool                favouriteSet_{};
    Look                favourite_{};
    bool                beforeFavouriteSet_{};
    Look                beforeFavourite_{};
    Edit                edit_{};
    std::uint8_t        app_{};
    bool                on_{true};

    std::array<bool, Ring::chips> hot_{};

    std::uint32_t step_{stepOrigin};
    std::uint32_t phase_{};
    TimePoint     start_{};
    TimePoint     next_{};
    TimePoint     slotsNext_{};
    TimePoint     autoNext_{};
    TimePoint     overlayUntil_{};
    TimePoint     lastInput_{};
    bool          wentHome_{};
    Overlay       shown_{};
    bool          started_{};
    bool          overlay_{};
    bool          dirty_{true};
    bool          slotsDirty_{true};

    Patterns::Output                            out_{};
    std::array<Ktd::Colour::Value, Ring::chips> slots_{};
    std::array<Palette::Box, Ring::chips>       boxes_{};
};
