#include "ApplicationConfig.hpp"
#include "Remote.hpp"
#include "Ui.hpp"
//

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <kvasir/StartUp/StartUp.hpp>
#include <kvasir/Util/Rollover.hpp>
#include <kvasir/Util/using_literals.hpp>
#include <string_view>
#include <tuple>

namespace {

constexpr std::chrono::seconds settingsDelay{10};

/// The three drivers in Ring order, so that whatever is done to one is written once.
template<typename... Devices>
struct Drivers {
    std::tuple<Devices&...> devices;

    void forEach(auto&& f) {
        std::size_t chip = 0;
        std::apply([&](auto&... d) { (f(chip++, d), ...); }, devices);
    }

    /// Nothing of a frame is still waiting or on the wire, on any of the three.
    [[nodiscard]] bool idle() {
        return std::apply([](auto&... d) { return (!d.template pending<Ktd::Select>() && ...); },
                          devices);
    }
};

template<typename... Devices>
Drivers(std::tuple<Devices&...>) -> Drivers<Devices...>;

void logStatus(std::size_t                chip,
               Ktd::Status::Sample const& s) {
    if(!s.idMatches()) { UC_LOG_W("driver {}: ID {:#x}, expected {:#x}", chip, s.id, Ktd::chipId); }
    if(s.fault()) {
        UC_LOG_E("driver {}: short {} dropout {} hot {} uv/ot {}",
                 chip,
                 s.shortCircuit(),
                 s.brightExtend(),
                 s.coolExtend(),
                 s.underVoltageOrOverTemp());
    } else {
        UC_LOG_D("driver {}: ok, die revision {}", chip, s.dieRevision());
    }
}

}   // namespace

int main() {
    // the boot line (version, reset cause, what the run before ended in) came from Boot::Report before main

    Bus1 bus1{};
    Bus2 bus2{};
    Bus3 bus3{};

    Drivers drivers{std::tie(bus1.get<Led1>(), bus2.get<Led2>(), bus3.get<Led3>())};

    Ui<Clock> ui{};

    // the remote control: duplex channel 0 ("control") of the log backend, see Remote.hpp
    Remote<Clock, HW::ComBackend::DuplexChannel<0>> remote{};

    if(auto const& stored = Settings::value(); stored.magic == StoredSettings::magicValue) {
        ui.lamp().restore(stored.saved);
        UC_LOG_D("settings restored");
    } else {
        UC_LOG_D("no stored settings, defaults");
    }
    auto settingsChanged = Clock::time_point::max();

    // Thermal: the KTD2061 has no temperature to read, only two flags in MONITOR (data sheet,
    // "MONITOR Status Register"): CE_STAT - the die is over the CoolExtend threshold, 90 C as
    // CONTROL is written here, and the part is already scaling its currents down - and
    // UV/OT_STAT - under-voltage lockout or thermal shutdown (150 C). A driver that stays hot
    // costs a brightness level every HotStep; UV/OT switches the ring off.
    constexpr std::chrono::seconds hotStep{10};
    constexpr std::chrono::seconds statusPeriod{30};
    auto                           hotSince   = Clock::time_point::max();
    auto                           statusNext = Clock::time_point{};

    /// The mode each driver has been told, see where CONTROL is set.
    struct ModeSync {
        std::uint8_t mode{};
    };

    std::array<ModeSync, Ring::chips> modeSync{};

    std::array<Ktd::Status::Sample, Ring::chips> lastStatus{};
    std::array<bool, Ring::chips>                statusSeen{};

    auto encoderCount = Encoder::cnt.load();

    // One line for what the ring is doing, whichever of lamp and apps has it. Kept to short
    // lines on purpose: the long one this started as never made it through the log.
    auto const logState = [&](Clock::time_point now) {
        using App        = Ui<Clock>::App;
        auto const& lamp = ui.lamp();
        if(!lamp.on()) {
            UC_LOG_D("state: OFF (was in {})", ui.app());
            return;
        }
        switch(ui.active()) {
        case App::dimmer:   // the lamp is what is showing, and its brightness what is turned
        case App::lamp:
            UC_LOG_D("state: lamp, {} / {}{}, editing {}",
                     lamp.pattern().name,
                     lamp.palette().name,
                     lamp.link() ? std::string_view{" (linked)"} : std::string_view{},
                     lamp.edit());
            UC_LOG_D("       speed {}, brightness {}, auto {}, knob accel {}, {} mA",
                     lamp.speed(),
                     lamp.brightness(),
                     lamp.autoLevel(),
                     lamp.knob(),
                     ui.current() / 1000U);
            if(lamp.editing() == Animator<Clock>::Edit::apps) {
                if(lamp.app() == 0) {
                    UC_LOG_D("       apps menu: stay in the lamp (click moves on to pattern)");
                } else {
                    UC_LOG_D("       apps menu: {} (click starts it)",
                             Ui<Clock>::appNames[lamp.app()]);
                }
            }
            break;
        case App::timer:
            {
                auto const left = ui.timer().secondsLeft(now);
                UC_LOG_D("state: timer {}, {}:{:02} left",
                         ui.timer().stateName(),
                         left / 60U,
                         left % 60U);
            }
            break;
        case App::watch:
            {
                auto const t = static_cast<std::uint32_t>(ui.watch().seconds(now));
                UC_LOG_D("state: clock {}, {:02}:{:02}:{:02}",
                         ui.watch().stateName(),
                         t / 3600U == 0 ? 12U : t / 3600U,
                         t / 60U % 60U,
                         t % 60U);
            }
            break;
        case App::stopTheLight:
            UC_LOG_D("state: stop the light, level {}, {}",
                     ui.stopTheLight().level(),
                     ui.stopTheLight().result(now));
            break;
        case App::simon:
            UC_LOG_D("state: simon {}, round {}, played {}, knob on quarter {}",
                     ui.simon().stateName(),
                     ui.simon().length(),
                     ui.simon().played(),
                     ui.simon().cursor());
            break;
        default:
            {
                // the rest say it with Apps::Info: a state and a number, see each app for which
                auto const info = ui.appInfo(now);
                UC_LOG_D("state: {}, state {}, value {}", ui.app(), info.state, info.value);
            }
            break;
        }
    };
    logState(Clock::now());

    while(true) {
        auto const now = Clock::now();

        // DEBUG: one line per EIC interrupt on the encoder's A pin
        Encoder::drain([](auto const& e) {
            UC_LOG_T("enc edge: A {} B {} dt {}us added {} cnt {}",
                     e.a,
                     e.b,
                     e.sinceLastUs,
                     e.added,
                     e.cnt);
        });

        if(auto const count = Encoder::cnt.load(); count != encoderCount) {
            // the signed distance of the two wrapping counts
            using Count      = Kvasir::Rollover<std::uint32_t>;
            auto const delta = Count{count} - Count{encoderCount};
            encoderCount     = count;
            auto const held  = ui.buttonHeld();
            auto const steps = ui.turn(delta, now);
            UC_LOG_D("knob: {} detent -> {} steps (accel {}){}",
                     delta,
                     steps,
                     ui.lamp().knob(),
                     held ? std::string_view{", button held"} : std::string_view{});
        }

        Button::handler([&](Button::Event::Type event) {
            switch(event) {
            case Button::Event::Type::hit:
                UC_LOG_D("button: down");
                ui.hit(now);
                break;
            case Button::Event::Type::releaseShort:
                UC_LOG_D("button: up (short)");
                ui.releaseShort(now);
                break;
            case Button::Event::Type::longPress:
                UC_LOG_D("button: held for a long press");
                ui.longPress();
                break;
            case Button::Event::Type::releaseLong:
                UC_LOG_D("button: up (after long press)");
                ui.releaseLong();
                break;
            }
        });

        remote.turn(ui, now);
        ui.tick(now, drivers.idle());
        if(auto const gesture = ui.gesture(); gesture != Ui<Clock>::Gesture::none) {
            UC_LOG_I("-> {}", Ui<Clock>::name(gesture));
            logState(now);
        }

        // Settings go to the RWW EEPROM once they have been left alone for a while: a row has
        // a limited number of erase cycles, and a turn of the knob is dozens of changes.
        if(ui.lamp().saved() != Settings::value().saved
           || Settings::value().magic != StoredSettings::magicValue)
        {
            if(settingsChanged == Clock::time_point::max()) { settingsChanged = now; }
            if(now - settingsChanged > settingsDelay) {
                Settings::value()
                  = {.magic = StoredSettings::magicValue, .saved = ui.lamp().saved()};
                Settings::writeValue();
                settingsChanged = Clock::time_point::max();
                UC_LOG_D("settings stored");
            }
        } else {
            settingsChanged = Clock::time_point::max();
        }

        // Handing over the whole state every turn is the engine's idiom: set() sends nothing for
        // a value the driver already holds.
        drivers.forEach([&](std::size_t chip, auto& driver) {
            // CONTROL and the currents are two writes, and between night and normal mode they
            // have to change together: the same codes are sixteen times the current in normal
            // mode (data sheet, "Night Mode"). Whichever goes first, the part fades towards a
            // wrong target until the other arrives - towards 16x if the mode goes up first, which
            // on the fastest fade is a flash of some 15 % (seen on the ring as "a short blip" on
            // the way from 0 to 15), but only towards 1/16 the other way round, which is under
            // a percent and cannot be seen. So the write that makes it DIMMER always goes first
            // and the other is held back until that one is on the wire: going up the currents,
            // going down the mode.
            auto const control = ui.control();
            auto const mode    = static_cast<std::uint8_t>(control >> 6U);
            auto&      sync    = modeSync[chip];
            auto const night   = std::to_underlying(Ktd::Mode::night);
            auto const normal  = std::to_underlying(Ktd::Mode::normal);
            if(sync.mode == night && mode == normal) {
                driver.template set<Ktd::Colour>(ui.slots(chip));
                if(!driver.template pending<Ktd::Colour>()) { sync.mode = mode; }
                driver.template set<Ktd::Control>(static_cast<std::uint8_t>(
                  (control & 0x3FU) | static_cast<unsigned>(sync.mode << 6U)));
            } else if(sync.mode == normal && mode == night) {
                driver.template set<Ktd::Control>(control);
                if(!driver.template pending<Ktd::Control>()) { sync.mode = mode; }
                if(sync.mode == mode) { driver.template set<Ktd::Colour>(ui.slots(chip)); }
            } else {
                sync.mode = mode;
                driver.template set<Ktd::Control>(control);
                driver.template set<Ktd::Colour>(ui.slots(chip));
            }
            driver.template set<Ktd::Select>(ui.frame()[chip]);

            if(driver.fresh()) {
                auto const& status = driver.latest();
                if(!statusSeen[chip] || status != lastStatus[chip]) {
                    statusSeen[chip] = true;
                    lastStatus[chip] = status;
                    logStatus(chip, status);
                }
                ui.lamp().setHot(chip, status.coolExtend());
            }
        });

        {
            bool hot  = false;
            bool dead = false;
            for(std::size_t chip = 0; chip < Ring::chips; ++chip) {
                hot  = hot || (statusSeen[chip] && lastStatus[chip].coolExtend());
                dead = dead || (statusSeen[chip] && lastStatus[chip].underVoltageOrOverTemp());
            }
            if(dead && ui.lamp().on()) {
                UC_LOG_E("a driver reports under-voltage or thermal shutdown: ring off");
                ui.shutDown();
            }
            if(!hot) {
                hotSince = Clock::time_point::max();
            } else if(hotSince == Clock::time_point::max()) {
                hotSince = now;
            } else if(now - hotSince > hotStep) {
                hotSince = now;
                if(ui.dimForHeat(now)) {
                    UC_LOG_W("a driver has been over 90 C for 10 s: brightness down a level");
                }
            }
            if(now >= statusNext) {
                statusNext = now + statusPeriod;
                // one word a driver, so that the line cannot be misread: "ok" is cool and powered
                auto const word = [&](std::size_t chip) {
                    return !statusSeen[chip] ? std::string_view{"no answer yet"}
                         : lastStatus[chip].underVoltageOrOverTemp()
                           ? std::string_view{"UNDER-VOLTAGE/SHUTDOWN"}
                         : lastStatus[chip].coolExtend()
                           ? std::string_view{"HOT (over 90 C, derating)"}
                           : std::string_view{"ok"};
                };
                UC_LOG_I("drivers: 0 {}, 1 {}, 2 {} - ring {} mA",
                         word(0),
                         word(1),
                         word(2),
                         ui.current() / 1000U);
            }
        }

        // The CAN bootloader this firmware used to carry is gone; the transceiver is not. Frames
        // are logged so the bus can still be seen during bring-up.
        if(auto const msg = Can::recv(); msg) { UC_LOG_D("can: id {}", msg->id()); }

        // the queued masters' own turns, before the parts' (kvasir_devices I2C/Bus.hpp turn()): they start what was
        // queued during a NAK's settle (else it waits for the engine's 2 s in-flight timeout) and run the transfer
        // timeout, the stuck-SDA recovery and the dead-bus watch. This loop runs no Hook::MainLoop, where the masters'
        // Extends would put them.
        I2C1::turn();
        I2C2::turn();
        I2C3::turn();
        bus1.turn();
        bus2.turn();
        bus3.turn();
        // a write the NVM controller refused, retried from here: this loop calls its drivers' handlers itself and never
        // runs Startup::run<Kvasir::Hook::MainLoop>(), which is where a listed store's maintain() would run
        Settings::turn();
        Runtime::StackProtector::turn();
        Runtime::Guard::turn();   // the boot guard: a run this long is healthy
    }
}

template struct Kvasir::Startup::Start<Startup>;
