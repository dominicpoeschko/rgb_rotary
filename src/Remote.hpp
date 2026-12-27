#pragma once
#include "Protocol.hpp"
#include "Ui.hpp"
//

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <kvasir/Util/StaticVector.hpp>
#include <span>
#include <variant>

/// The ring's end of the remote control: Protocol.hpp over duplex channel `Channel` of the log
/// backend, which uc_log_printer bridges to a socket (duplex.0.sock). Commands do what the knob and the
/// button do, or set a setting directly; the State goes out whenever it has changed.
template<typename Clock, typename Channel>
struct Remote {
    using TimePoint = typename Clock::time_point;
    using UiT       = Ui<Clock>;
    using Lamp      = typename UiT::Lamp;

    void turn(UiT&      ui,
              TimePoint now) {
        receive(ui, now);

        // what could not be written last time goes first: the up buffer takes what fits
        if(!flush()) { return; }
        if(namesLeft_ != 0) {
            send(Protocol::Report{nextName()});
            return;
        }
        if(ui.active() == UiT::App::pcKnob) {
            if(auto const input = ui.pcKnob().take(); input.steps != 0 || input.clicks != 0) {
                send(Protocol::Report{
                  Protocol::Input{.steps = input.steps, .clicks = input.clicks}
                });
                return;
            }
        }
        // The current flutters with every frame of a pattern: on its own it is worth a State
        // a second, not one a frame.
        auto const current = state(ui, now);
        auto       steady  = current;
        steady.milliamps   = sent_.milliamps;
        if(stateWanted_ || steady != sent_ || (current != sent_ && now - sentAt_ > currentPeriod)) {
            stateWanted_ = false;
            sent_        = current;
            sentAt_      = now;
            send(Protocol::Report{current});
        }
    }

private:
    static constexpr std::chrono::seconds currentPeriod{1};

    static constexpr std::size_t nameCount
      = Patterns::all.size() + Palette::all.size() + UiT::appNames.size() + Lamp::editNames.size();

    void receive(UiT&      ui,
                 TimePoint now) {
        std::array<std::byte, 32> chunk{};
        auto const                got = Channel::read(chunk);
        for(auto const byte : got) {
            if(in_.size() == in_.max_size()) { in_.clear(); }
            in_.push_back(byte);
        }
        while(!in_.empty()) {
            Protocol::Command command{};
            auto const        result = Protocol::Packager::unpack(in_, command);
            auto const        used   = result ? result->consumed : result.error().consumed;
            in_.erase(in_.begin(), std::next(in_.begin(), static_cast<std::ptrdiff_t>(used)));
            if(!result) {
                if(used == 0) { break; }
                continue;
            }
            std::visit([&](auto const& c) { run(ui, now, c); }, command);
        }
    }

    void run(UiT&                  ui,
             TimePoint             now,
             Protocol::Turn const& turn) {
        if(turn.held) {
            ui.remoteBrightness(turn.steps, now);
        } else {
            ui.turnBy(turn.steps, now);
        }
    }

    void run(UiT&                   ui,
             TimePoint              now,
             Protocol::Press const& press) {
        switch(press.button) {
        case Protocol::Button::click:       ui.remoteClick(now); break;
        case Protocol::Button::doubleClick: ui.remoteDoubleClick(now); break;
        case Protocol::Button::longPress:   ui.longPress(); break;
        }
    }

    void run(UiT&                 ui,
             TimePoint            now,
             Protocol::Set const& set) {
        auto&      lamp  = ui.lamp();
        auto const index = static_cast<std::size_t>(std::max<std::int32_t>(set.value, 0));
        switch(set.field) {
        case Protocol::Field::pattern:           lamp.setPattern(index, now); break;
        case Protocol::Field::palette:           lamp.setPalette(index); break;
        case Protocol::Field::speed:             lamp.setSpeed(set.value); break;
        case Protocol::Field::brightness:        lamp.setBrightness(index); break;
        case Protocol::Field::autoCycle:         lamp.setAuto(index, now); break;
        case Protocol::Field::knob:              lamp.setKnob(index); break;
        case Protocol::Field::app:               ui.remoteApp(index, now); break;
        case Protocol::Field::on:                lamp.setOn(set.value != 0); break;
        case Protocol::Field::favourite:         lamp.setFavourite(set.value != 0); break;
        case Protocol::Field::link:              lamp.setLink(set.value != 0); break;
        case Protocol::Field::ramp:              lamp.setRamp(index); break;
        case Protocol::Field::balanceRed:
        case Protocol::Field::balanceGreen:
        case Protocol::Field::balanceBlue:
        case Protocol::Field::balanceGreenFloor:
        case Protocol::Field::balanceBlueFull:
            {
                auto       balance = lamp.balance();
                auto const gain
                  = static_cast<std::uint8_t>(std::clamp<std::int32_t>(set.value, 0, 255));
                (set.field == Protocol::Field::balanceRed          ? balance.redAtFull
                 : set.field == Protocol::Field::balanceGreen      ? balance.greenWhenDim
                 : set.field == Protocol::Field::balanceBlue       ? balance.blueWhenDim
                 : set.field == Protocol::Field::balanceGreenFloor ? balance.greenAtFloor
                                                                   : balance.blueAtFull) = gain;
                lamp.setBalance(balance);
            }
            break;
        }
        ui.remoteChanged();
    }

    void run(UiT& ui,
             TimePoint,
             Protocol::Gauge const& gauge) {
        ui.pcKnob().gauge(gauge.level, gauge.pixel);
    }

    void run(UiT&,
             TimePoint,
             Protocol::Get const& get) {
        if(get.names) { namesLeft_ = nameCount; }
        stateWanted_ = true;
    }

    [[nodiscard]] Protocol::Name nextName() {
        auto index = nameCount - namesLeft_;
        --namesLeft_;
        if(index < Patterns::all.size()) {
            return Protocol::makeName(Protocol::NameKind::pattern,
                                      index,
                                      Patterns::all.size(),
                                      Patterns::all[index].name);
        }
        index -= Patterns::all.size();
        if(index < Palette::all.size()) {
            return Protocol::makeName(Protocol::NameKind::palette,
                                      index,
                                      Palette::all.size(),
                                      Palette::all[index].name);
        }
        index -= Palette::all.size();
        if(index < UiT::appNames.size()) {
            return Protocol::makeName(Protocol::NameKind::app,
                                      index,
                                      UiT::appNames.size(),
                                      UiT::appNames[index]);
        }
        index -= UiT::appNames.size();
        return Protocol::makeName(Protocol::NameKind::edit,
                                  index,
                                  Lamp::editNames.size(),
                                  Lamp::editNames[index]);
    }

    [[nodiscard]] static Protocol::State state(UiT&      ui,
                                               TimePoint now) {
        auto const&     lamp = ui.lamp();
        Protocol::State s{.on                = lamp.on(),
                          .app               = static_cast<std::uint8_t>(ui.active()),
                          .pattern           = lamp.patternIndex(),
                          .palette           = lamp.paletteIndex(),
                          .speed             = lamp.speed(),
                          .brightness        = lamp.brightness(),
                          .autoLevel         = lamp.autoLevel(),
                          .knob              = lamp.knob(),
                          .edit              = static_cast<std::uint8_t>(lamp.editing()),
                          .favouriteSet      = lamp.favouriteSet(),
                          .link              = lamp.link(),
                          .balanceRed        = lamp.balance().redAtFull,
                          .balanceGreen      = lamp.balance().greenWhenDim,
                          .balanceBlue       = lamp.balance().blueWhenDim,
                          .balanceGreenFloor = lamp.balance().greenAtFloor,
                          .balanceBlueFull   = lamp.balance().blueAtFull,
                          .ramp              = lamp.ramp(),
                          // in steps of 10 mA: an animation would otherwise be a State a frame
                          .milliamps = static_cast<std::uint16_t>(ui.current() / 10'000U * 10U)};
        auto const      info = ui.appInfo(now);
        s.appState           = info.state;
        s.appValue           = info.value;
        return s;
    }

    void send(Protocol::Report const& report) {
        out_.clear();
        outSent_ = 0;
        if(!Protocol::Packager::pack(out_, report)) { out_.clear(); }
        static_cast<void>(flush());
    }

    /// True when nothing is waiting to go out any more.
    [[nodiscard]] bool flush() {
        auto const pending = std::span<std::byte const>{out_}.subspan(outSent_);
        auto const rest    = Channel::write(pending);
        // nobody listening (no debugger): drop it rather than wait for ever
        if(rest.size() == pending.size() && !pending.empty() && ++stalled_ > 10'000U) {
            out_.clear();
            outSent_   = 0;
            namesLeft_ = 0;
            stalled_   = 0;
        }
        if(rest.size() != pending.size()) { stalled_ = 0; }
        outSent_ += pending.size() - rest.size();
        return outSent_ == out_.size();
    }

    Kvasir::StaticVector<std::byte, 96> in_;
    Kvasir::StaticVector<std::byte, 72> out_;
    std::size_t                         outSent_{};
    std::size_t                         namesLeft_{};
    std::uint32_t                       stalled_{};
    bool                                stateWanted_{true};
    Protocol::State                     sent_{};
    TimePoint                           sentAt_{};
};
