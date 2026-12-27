#pragma once

// uc_log.hpp reads kvasir_config.hpp (log sink, log clock) before anything else; every other header in
// any order.
#include "chip/chip.hpp"
#include "uc_log/uc_log.hpp"

namespace HW {
static constexpr auto crystalSpeed = 8'000'000;

using ComBackend = uc_log::ComBackend<uc_log::Tag::User>;

struct ClockSettings {
    /// XOSC 8 MHz -> DPLL96M at 48 MHz -> GCLK0 through chip_atsamc21's Tree (chip/ClockTree.hpp),
    /// the numbers from the target (chip/Dpll.hpp on chip/ClockLimits.hpp): the lowest DCO, 48 MHz,
    /// from a 1 MHz reference (8 MHz / (2 x 4), DIV 3) inside the 32 kHz..2 MHz f_IN of SAM C20/C21
    /// Table 45-52; the wait states from Table 45-41 (1 WS only to 38 MHz: 2). XOSC as the chip's
    /// XOSC::Options default (GAIN for 8 MHz, AMPGC, RUNSTDBY, STARTUP 64 cycles, ONDEMAND off).
    /// LBYPASS on (the Tree's default): below 25 C a spurious unlock halts the DPLL output,
    /// workaround LBYPASS = 1 before ENABLE (SAM C20/C21 errata DS80000740T 1.25.1, PDF page 56:
    /// every E/G/J revision B..H). DPLL RUNSTDBY on. RWS goes up after CLKRDY, before the switch
    /// (27.5.2). The same tree as psu_hmi's.
    using Tree = Kvasir::Clocks::Sam::Tree<
      {.cpu = clockSpeedValue, .source = {.hz = crystalSpeed}, .dpllRunStandby = true}>;
    static_assert(Tree::dpll.div == 3 && Tree::dpll.ldr == 47 && Tree::dpll.ldrFrac == 0
                    && Tree::dpll.presc == 0 && Tree::dpll.gclkDiv == 1 && Tree::waitStates == 2,
                  "the expected solver result");

    /// What peripheryClockInit routes, as Startup resources (atsam_common Clocks.hpp): generator 0
    /// (the DPLL at ClockSpeed, gclkDiv 1) to SERCOM0/1/3, generator 4 (XOSC / 1) to CAN0. Each
    /// driver claims its core clock at the clockSpeed its config says; the main clock and the
    /// processor clock SysTick counts come from the Tree.
    using Provides = brigand::append<
      Tree::Provides,
      brigand::list<Kvasir::Hal::Clk<Kvasir::Clocks::ClkSercomCore<0>, clockSpeedValue>,
                    Kvasir::Hal::Clk<Kvasir::Clocks::ClkSercomCore<1>, clockSpeedValue>,
                    Kvasir::Hal::Clk<Kvasir::Clocks::ClkSercomCore<3>, clockSpeedValue>,
                    Kvasir::Hal::Clk<Kvasir::Clocks::ClkCan<0>, crystalSpeed>>>;

    static void coreClockInit() { Tree::coreClockInit(); }

    static void peripheryClockInit() {
        using namespace Kvasir::GCLK;
        apply(GenericClockGenerator<2, GeneratorSource::xosc, 1 << 20>::enable(),
              GenericClockGenerator<4, GeneratorSource::xosc, 1>::enable(),
              Kvasir::Register::sequencePoint,
              PeripheralChannelController<0, Peripheral::sercom0Core>::enable(),
              PeripheralChannelController<0, Peripheral::sercom1Core>::enable(),
              PeripheralChannelController<0, Peripheral::sercom3Core>::enable(),
              PeripheralChannelController<0, Peripheral::eic>::enable(),
              PeripheralChannelController<4, Peripheral::can0>::enable());
    }
};
}   // namespace HW
