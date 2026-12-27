#pragma once
#include "HWConfigCommon.hpp"

namespace HW {
namespace Pin {
    using sw_ro_a   = decltype(makePinLocation(Kvasir::Io::portA, Kvasir::Io::pin6));
    using sw_ro_b   = decltype(makePinLocation(Kvasir::Io::portA, Kvasir::Io::pin7));
    using sda1      = decltype(makePinLocation(Kvasir::Io::portA, Kvasir::Io::pin8));
    using scl1      = decltype(makePinLocation(Kvasir::Io::portA, Kvasir::Io::pin9));
    using sda2      = decltype(makePinLocation(Kvasir::Io::portA, Kvasir::Io::pin16));
    using scl2      = decltype(makePinLocation(Kvasir::Io::portA, Kvasir::Io::pin17));
    using sw_button = decltype(makePinLocation(Kvasir::Io::portA, Kvasir::Io::pin19));
    using sda3      = decltype(makePinLocation(Kvasir::Io::portA, Kvasir::Io::pin22));
    using scl3      = decltype(makePinLocation(Kvasir::Io::portA, Kvasir::Io::pin23));
    using can_tx    = decltype(makePinLocation(Kvasir::Io::portA, Kvasir::Io::pin24));
    using can_rx    = decltype(makePinLocation(Kvasir::Io::portA, Kvasir::Io::pin25));
}   // namespace Pin

/// One KTD2061 per bus: all three answer at 0x68, and three buses let a frame's three writes go
/// out at the same time. 1 MHz is the part's limit (data sheet rev 04e, Features).
template<int Instance, typename Sda, typename Scl>
struct I2CConfig {
    static constexpr auto clockSpeed = clockSpeedValue;

    static constexpr auto instance       = Instance;
    static constexpr auto sdaPinLocation = Sda{};
    static constexpr auto sclPinLocation = Scl{};
    static constexpr auto baudRate       = 1'000'000;
    static constexpr auto isrPriority    = 3;
};

using I2C1Config = I2CConfig<0, Pin::sda1, Pin::scl1>;
using I2C2Config = I2CConfig<1, Pin::sda2, Pin::scl2>;
using I2C3Config = I2CConfig<3, Pin::sda3, Pin::scl3>;

struct CANConfig {
    static constexpr auto clockSpeed = crystalSpeed;

    static constexpr auto instance      = 0;
    static constexpr auto rxPinLocation = Pin::can_rx{};
    static constexpr auto txPinLocation = Pin::can_tx{};
    static constexpr auto baudRate      = 500'000;
    static constexpr auto isrPriority   = 3;
};

}   // namespace HW
