#pragma once
#include "HWConfig.hpp"
///

#include "DebugEncoder.hpp"

#include <chip/atsam_common/CAN.hpp>
#include <chip/atsam_common/EIC.hpp>
#include <chip/atsam_common/NVMCTRL.hpp>
#include <chip/atsam_common/SamPushButton.hpp>
#include <chip/atsam_common/SamRotaryEncoder.hpp>
#include <chip/atsam_common/Sercom_I2CQueued.hpp>
#include <chrono>
#include <kvasir/Devices/I2C/Bus.hpp>
#include <kvasir/Devices/I2C/Device.hpp>
#include <kvasir/Devices/I2C/chips/Ktd2061.hpp>
#include <kvasir/Runtime/Standard.hpp>
#include <kvasir/StartUp/StartUp.hpp>

using Clock = HW::SystickClock;
// the fault handler, the stack protector, a boot-loop guard and the boot report (kvasir/Runtime/Standard.hpp)
using Runtime = Kvasir::Runtime::Standard<Clock>;

/// The NVIC priority of the EIC interrupt, which the encoder and the button share.
inline constexpr int eicPriorityValue = 2;

// A short release and a long press are the gestures; Ui makes clicks and double clicks of the
// short ones. useLongRelease is on so that letting go after a long press is its own event
// rather than a second, short one; useHit because press-and-turn and the games need to know
// when the button goes down.
struct ButtonConfig {
    static constexpr auto useHit          = true;
    static constexpr auto useShortRelease = true;
    static constexpr auto useLong         = true;
    static constexpr auto useLongRelease  = true;
    static constexpr auto longPressTime   = std::chrono::milliseconds{700};
    static constexpr auto invert          = false;
    static constexpr auto eicPriority     = eicPriorityValue;
};

// A whole quadrature cycle per detent: A pulses high for ~5 ms on every click (measured with
// DebugEncoder), so only one of its edges may count. The falling one is the arrival in the detent.
struct RotaryConfig {
    // Acceleration is a setting now (Ui::KnobCurves) and so is done in Ui, from the time between
    // detents as the main loop sees them; the driver's is fixed at compile time.
    static constexpr auto useAcceleration = false;
    static constexpr auto edge            = Kvasir::EIC::InterruptType::edgeFall;
    static constexpr auto eicPriority     = eicPriorityValue;
};

using Button = Kvasir::SamPushButton<Clock, HW::Pin::sw_button, 4, ButtonConfig>;
// DEBUG: DebugEncoder records every EIC edge, see DebugEncoder.hpp. Take the wrapper out again.
using Encoder = DebugEncoder<
  Clock,
  HW::Pin::sw_ro_a,
  HW::Pin::sw_ro_b,
  Kvasir::SamRotaryEncoder<Clock, HW::Pin::sw_ro_a, HW::Pin::sw_ro_b, std::uint32_t, RotaryConfig>>;

using Eic = Kvasir::EIC::EicBase;

// One KTD2061 on each bus, so a frame's three writes go out at the same time. Queue depth 2 is
// already slack for a single device; the callback size holds the engine's completion lambda.
using I2C1 = Kvasir::Sercom::I2C::I2CBehaviorQueued<HW::I2C1Config, Clock, 2, 16>;
using I2C2 = Kvasir::Sercom::I2C::I2CBehaviorQueued<HW::I2C2Config, Clock, 2, 16>;
using I2C3 = Kvasir::Sercom::I2C::I2CBehaviorQueued<HW::I2C3Config, Clock, 2, 16>;

// What a driver is brought up with, spelled out because it decides how bright the ring is before
// anything else has been written: night mode is a sixteenth of the current (CONTROL EN_MODE 01,
// 0 to 1.5 mA). The Animator rewrites CONTROL with the brightness setting and each pattern's fade
// rate as soon as it runs.
using Ktd = Kvasir::I2C::Chips::Ktd2061<0x68,
                                        Kvasir::I2C::Chips::Ktd2061Detail::Mode::night,
                                        Kvasir::I2C::Chips::Ktd2061Detail::FadeRate::ms1000,
                                        Kvasir::I2C::Chips::Ktd2061Detail::CoolExtend::c90>;

using Led1 = Kvasir::I2C::Device<I2C3, Clock, Ktd>;
using Led2 = Kvasir::I2C::Device<I2C1, Clock, Ktd>;
using Led3 = Kvasir::I2C::Device<I2C2, Clock, Ktd>;

// A Bus per wire: each checks its own queue depth and bus load. They are separate buses on
// purpose - one KTD2061 answers at 0x68, so three of them cannot share one.
using Bus1 = Kvasir::I2C::Bus<I2C3, Clock, Led1>;
using Bus2 = Kvasir::I2C::Bus<I2C1, Clock, Led2>;
using Bus3 = Kvasir::I2C::Bus<I2C2, Clock, Led3>;

using Can = Kvasir::CAN::CANBehavior<HW::CANConfig, Clock>;

// Eic is the EIC's clock and enable; Encoder and Button each bring their own EXTINT line (pin,
// sense, filter) and their share of the EIC interrupt, and Encoder its B pin as an input.
// Animator (Ring.hpp) needs the Ktd alias above
#include "Animator.hpp"

/// What is kept in the RWW EEPROM array. The magic tells a written store from the zeros the
/// emulator hands out for an erased or damaged one - all zeros would be a valid, and useless,
/// set of settings: speed 0, brightness 0. It is a constant: nothing tells one image's layout
/// from another's (a store of another size fails the emulator's CRC and reads as zeros).
struct StoredSettings {
    static constexpr std::uint8_t magicValue = 0xAE;

    std::uint8_t           magic{};
    Animator<Clock>::Saved saved{};

    [[nodiscard]] constexpr bool operator==(StoredSettings const&) const = default;
};

// Two rows of the RWWEE array (.eeprom in the linker script, 0x00400000), written with the RWWEE
// erase-row and write-page commands (SAM C21 data sheet, NVMCTRL, CTRLA.CMD 0x1A and 0x1C); the
// core keeps running from the main array meanwhile ("NVM Read").
// A write the NVM controller refuses stays pending; main() calls maintain(), which retries it.
using Settings = Kvasir::EepromEmulator<Clock, StoredSettings, 2, Kvasir::Nvm::Array::rwwee>;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Runtime,
                                         Eic,
                                         Encoder,
                                         Button,
                                         I2C1,
                                         I2C2,
                                         I2C3,
                                         Can>;
