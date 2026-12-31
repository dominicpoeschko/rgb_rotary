# rgb_rotary

Firmware for a 31-LED RGB ring with a rotary encoder, on an ATSAMC21E17A (128 KiB flash,
16 KiB RAM) and the Kvasir SDK.

## Hardware

The two boards, controller and LED ring: [rgb_rotary_hw](https://github.com/dominicpoeschko/rgb_rotary_hw) (KiCad).

| What | Where |
| --- | --- |
| Rotary encoder A/B | PA6, PA7, on the EIC (falling edge of A: one full quadrature cycle per detent), with acceleration |
| Push button | PA19, on the EIC, debounce 4 |
| KTD2061 #1 (12 LEDs), 0x68 | sercom0 I2C at 1 MHz: SDA PA8, SCL PA9 |
| KTD2061 #2 (12 LEDs), 0x68 | sercom1 I2C at 1 MHz: SDA PA16, SCL PA17 |
| KTD2061 #3 (12 LEDs), 0x68 | sercom3 I2C at 1 MHz: SDA PA22, SCL PA23 |
| CAN0, 500 kbit | PA24 TX, PA25 RX |

The core runs at 48 MHz off an 8 MHz crystal through the DPLL. All three LED drivers answer at
0x68, which is why they are on three separate buses rather than one - and it means a frame's
three writes go out at the same time rather than one after another.

A KTD2061 holds **two** colours, not twelve: six current registers (R G B twice, 125 µA a
step, 192 = 24 mA full scale) and six select registers, four bits per LED. Those four bits are
an enable and one bit each for red, green and blue saying which of the two colours that channel
takes. So what one driver can show at a time is the **eight corners of the box its two colours
span in RGB** - and a whole frame costs six bytes on the wire. (Data sheet rev 04e, "Setting an
8-Color Palette" and the ISELA12 register; a converted copy is expected in
`~/datasheeds/i2c/KTD2061.md`.)

Every current change is cross-faded by the chip with an exponential time constant of 31 ms to
4 s (CONTROL FADE_RATE); that cannot be turned off, and the patterns lean on it: a comet's tail
is nothing but current still decaying.

## Using it

| Input | What it does |
| --- | --- |
| Turn | lamp: changes the setting being edited / app: whatever the app does with it |
| Press and turn | brightness, anywhere; the ring shows the level as an arc while you turn |
| Click | lamp: next setting: pattern → palette → speed → auto → knob → link → favourite → apps. The ring shows which for 0.8 s: one eighth of the ring, in that setting's place and colour (below) / app: its action |
| Double click | lamp: to the favourite look, and from there back to where you were / app: back to the lamp |
| Long press (0.7 s) | ring off (the drivers fade out and shut down) / on again |

A click acts as soon as the button comes up. A second one within 280 ms makes the pair a double
click: the lamp takes the first one's step back, an app is left. The two games take the button
going down instead.

### The lamp's settings

| Setting | Shown as | Turning it |
| --- | --- | --- |
| pattern | 1st eighth, white | the next pattern; the palette stays, unless `link` is on |
| palette | 2nd eighth, magenta | the next palette |
| speed | 3rd eighth, green | -8 … 8: through zero (held still) into running backwards. Shown as a green arc one way, a red one the other |
| auto | 4th eighth, cyan | on to the next pattern every 10 s / 30 s / 2 min / 10 min, or off (one red LED) |
| knob | 5th eighth, red | how the knob accelerates: off (one red LED) - a detent is a step, however fast - or gentle / medium / strong: the quicker the detents follow each other, the more each counts (`Ui::KnobCurves`). Shown as a yellow arc |
| link | 6th eighth, magenta | right: choosing a pattern also selects the palette it was made for (half the ring magenta). Left: pattern and palette are independent (one red LED) - the default |
| favourite | 7th eighth, yellow | right: keep this look (pattern, palette, speed) - the ring flashes green. Left: forget it - red |
| apps | the menu: six arcs | choose one - white is "stay in the lamp" - and click to start it |

Left alone for 15 s, the lamp goes back to **pattern**: whoever walks up and turns the knob gets
the next pattern, whatever was being set before. If you are lost: wait, or double click out of
an app, and you are there.

Look, brightness, auto, knob, link and the favourite are kept over a power cycle: they go to the RWW EEPROM
array (`Kvasir::EepromEmulator`, two rows at 0x00400000) once they have been left alone for
10 s.

The LEDs together are held to 400 mA (`Ui::CurrentBudget`): the ring could ask for 2.2 A, and the
supply answers a step to 744 mA - the whole ring going red at full brightness - with a power-on
reset. The budget is not a clip but the ceiling of the brightness scale (above). The log's state lines end in what the ring draws. Everything is logged (`just log release_log`).

**Temperature.** The KTD2061 has no temperature to read, only two flags (MONITOR register):
CoolExtend active - the die is over the threshold written to CONTROL, 90 °C here, and the part
is already scaling its currents down - and under-voltage / thermal shutdown (150 °C). A driver
that reports CoolExtend has its third of the ring turned to reds; one that stays hot costs a
brightness level every 10 s; under-voltage or shutdown switches the ring off. Every 30 s the log
has a line `drivers: 0 ok, 1 ok, 2 ok - ring 120 mA`.

### Apps

| App | |
| --- | --- |
| Spin | a light that follows the knob LED by LED - and that can be thrown: turn fast and it keeps going, its colour telling the speed. Click stops it |
| Timer | turn: minutes, one LED each from the top. Click: start / pause / resume. A green arc is the minutes left, a magenta hand goes round once a minute for the seconds; the last minute is the whole ring in red, draining. Turning while it runs adds or takes minutes. It keeps running in the background and takes the ring back when it is done |
| Clock | red hour hand, green minute hand, blue second; they add up where they cross. No battery behind it: it starts at twelve. Click: set hours → set minutes → run |
| Stop the light | press when the dot is on the green mark. Faster, narrower and the other way round with every hit; a miss shows the score in red |
| Simon | four coloured quarters. Watch the sequence, then turn to a quarter (dotted) and press; one longer every round |
| Mood light | the whole ring in ONE colour of your choosing - any colour, not one of a palette's eight: the knob goes round the colour wheel. Click: the knob goes from warm white to cold white instead |
| Decide | the ring in two to six coloured parts (turn). Click: a light runs round, slows down and stops on one; the winner blinks |
| Reaction | click, wait for the ring to go green, click again. The arc is your time, 20 ms an LED: green under 250 ms, yellow under 400. Too early is red |
| Metronome | turn: 30-240 bpm (shown as an arc while stopped). Click: start / stop. The one is the whole ring, two to four a quarter each |
| Stopwatch | click: go / stop. Blue second hand, a green LED a minute. Turning while stopped resets |
| Hot and cold | find the hidden spot: your light is blue far away, then cyan, green, yellow, red next to it. Click where you think it is; a hit shows the tries it took |
| Collect | you are the blue light; fetch the green one before it runs out (it turns yellow when close to). Less time for every one fetched; the score in red when you are too late, click to start over |
| Calm | breathe along with the arc: in, hold, out. Turn: 4-4-4-4, 4-7-8 or 5-5 |
| Sleep | turn: how long the lamp stays on, five minutes an LED. Click: armed, back to the lamp - which switches off when the time is up. Switching it on by hand calls it off |
| PC knob | the knob belongs to the computer: turns and clicks go to the host over the control port, and the host says what the ring shows. `just tui --volume` makes it the PipeWire volume (turn) and mute (click); green arc, red while muted |
| Dimmer | the lamp keeps showing, the knob is its brightness - a level a detent, no gauge over the picture |

### Palettes

A palette is a *box*: slot 0 and slot 1. A pixel takes each channel from one or the other, so
`White` is slot 0 as it is, `Base` is slot 1 as it is, and the six in between are the mixed
corners. Sunset (`255,110,0` / `60,0,140`) for instance gives orange, indigo, hot pink
`255,0,140`, olive `60,110,0`, ...

| Palette | Slot 0 / slot 1 |
| --- | --- |
| Spectrum | white / black - the eight saturated colours |
| Pastel | white / grey - the same, washed out |
| Sunset, Ocean, Forest, Ember, Ice, Candy | two colours each, see `src/Palette.hpp` |
| Wheel | two points on the colour wheel a third apart, turning once in 24 s |
| Tricolore | the same, but each driver's third of the ring a third of the wheel further on |
| Aurora, Lava, Gold, Neon | two colours each |
| Duo | two full-bright complementary hues going round the wheel |
| Seasons, Thirds | a box of its own for each driver: six colours on the ring at once, each staying in its third |

Slot values are perceptual (0-255) and go through a gamma 2.2 table generated at compile time.

**Brightness** has 16 levels in geometric steps - each the same factor brighter than the last,
which is what reads as even. The bottom is fixed (white at 12 night-mode codes: below that a
tint does not survive the rounding), the top is full scale or as much of it as the current budget
leaves for the picture being shown, and the levels between are interpolated in the logarithm, so
there are always sixteen distinct steps. Up to a sixteenth of full scale the drivers run in night
mode (every current ÷16, 0-1.5 mA), above it in normal mode.

A change of brightness is **walked** level by level on the chip's fastest fade instead of jumped:
the part fades every channel from its old current to its new one, so on a jump the channels keep
their old proportions for most of the fade while the brightness passes through levels whose white
balance is quite another - magenta went blue in mid-fade. How long a level lasts is the `ramp`
setting (5 to 80 ms, tui panel `r`). Where the walk crosses between night and normal mode, the
write that makes the ring dimmer goes first (currents on the way up, mode on the way down): the
other order flashes, because the same codes are sixteen times the current in normal mode.

**White balance** follows the LED current (`Palette::Balance`). Set by eye level by level on this
ring, the balance turned out flat up to about a tenth of full-scale current - red full, green and
blue a little under - and above that red has to come down by about 58 of 255 for every doubling
of the current (245 at 0.11 of full scale, 174 at 0.26, 155 at 0.35): green and blue LEDs lose
efficiency with current faster than red ones. Two white LEDs alone showed the same, so it is the
current through the LED and not the load on the supply. The firmware uses a line in the logarithm
of the current through those points; a second look
added the two ends (the bottom two levels a little green, true full current a little blue). What
is left to set by eye is five numbers (tui panel `w`, judged in the Dimmer app): red's gain at
full current, green's and blue's below the knee, green's at the very bottom, blue's at full current.

### Patterns

| Pattern | |
| --- | --- |
| Chase | the original: six colours on a virtual ring of 40, wobbling at wire speed |
| Comet | a head; the tail is the chip's fade |
| Rainbow | six hue arcs, turning |
| Theatre | every third LED, marching |
| Sparkle | dim ring, random flashes: up on a fast fade rate, down on a slow one |
| Breathe | the data sheet's recipe: slow fade rate in, fast one out |
| Arcs | the eight corners of the box, standing still - for the moving palettes |
| Fire | two flames up the sides from position 0 (`Patterns::Bottom`), the fade rate flickering with them |
| Bounce | Larson scanner |
| Spinner | red, green and blue hands at 1:5:25 that add up where they cross |
| Wave | blocks of the two colours, made for Tricolore |
| Meteors | three comets, red, green and blue, at three speeds, one against the others |
| Plasma | three seamless waves drifting against each other pick the hue |
| Ripple | a drop, and two wave fronts running round to meet on the far side |
| Rain | drops running from the top down either side |
| Heartbeat | lub-dub, then a rest |
| Lighthouse | two beams over a glowing ring |
| Confetti | two new LEDs a step in any hue, the rest fading |
| Police | red double flash, blue double flash |
| Kaleido | random colours mirrored left to right, melting into the next set |
| Gears | red teeth one way, blue the other, magenta where they mesh |
| Stack | LEDs drop in and pile up until the ring is full |
| Fireflies | a few lights come up on a 500 ms fade and die away on a 4 s one |
| Drift | pairs of LEDs take a new colour now and then, four seconds getting there: never still, never moving |
| Tide | an arc that comes in and goes out from the bottom, its edge a second wide |
| Wash | the whole ring cross-fades from hue to hue, 2 s fade |
| Wipe | a colour wiping round over the one before it, soft border |
| Halo | the comet on a one-second fade: the tail goes most of the way round |
| Trio | the three drivers' thirds breathing one after the other |
| Silk | Plasma slowed right down, on a two-second fade |
| Gradient | **experimental**: dithers between the two slots frame by frame and lets the fade engine average it |

A pattern is a `constexpr` function of two counters (`step`, and `phase` - one per frame that
really went out), so the patterns are tested by `static_assert`: the chase's first frame is
checked byte for byte against what the old firmware sent.

## Remote control

The firmware has a uc_log **duplex channel** called `control` next to its log channels
(`HWConfigCommon.hpp`). `uc_log_printer` - that is, `just log` - bridges it to a unix domain
socket, `build/rtt_log/<variant>/duplex.0.sock` (with `--transport tcp`: port 34600 on
127.0.0.1). What goes over it is `src/Protocol.hpp`, shared by
both ends: aglio-serialised `std::variant`s in `aglio::Packager` frames (start marker, length,
CRC-16).

| Host → ring (`Protocol::Command`) | |
| --- | --- |
| `Turn{steps, held}` | the knob, without acceleration; `held` is press-and-turn |
| `Press{click / doubleClick / longPress}` | the button |
| `Set{field, value}` | pattern, palette, speed, brightness, auto, knob, app, on, favourite, link, the six white-balance gains - directly |
| `Gauge{level, pixel}` | what the ring shows in the PC knob app |
| `Get{names}` | asks for the State, and with `names` for every list entry first |

| Ring → host (`Protocol::Report`) | |
| --- | --- |
| `State` | everything above plus what is being edited, the ring current and the app's own state; sent when asked for and whenever it changes (the current alone: once a second) |
| `Input{steps, clicks}` | the knob and the button while the PC knob app is up |
| `Name{kind, index, count, text}` | the pattern, palette, app and setting names, so the host knows none of them |

`tui/` is the other end, an RTXUI program (HTML templates and CSS in a terminal):

```
just log            # in one terminal: the log, and the TCP port
just tui            # in another: the remote control
just tui --dump brightness=6 pattern=13     # no screen: set, print what comes back for 2 s
just tui --dump pattern=13 until='^state .*pattern=13 '     # ... until a line matching each until=
just tui --render 140x50 until='ON' keys='2\e[B'           # the screen once, as text, after keys / clicks
just tui --volume                          # no screen: the ring is the PipeWire volume knob
just tui-test                              # the tui end to end against rgb_rotary_fake (tui/fake_ring.cpp)
```

Ten numbered panels, `w` for the white balance and `r` for the brightness ramp: lists for pattern, palette and app,
sliders for speed and brightness, rows of choices for auto cycle and knob acceleration, buttons for the knob, the
button, on/off and the favourite, and whether the palette follows the pattern. `1`-`9`, `0`, `w`, `r` or tab jump to a
panel (its title is filled while it has the focus), the arrows move in it - and moving is choosing: it is sent at
once. Up and down at a list's end or on a one-line panel go to the panel above or below, left and right between the
three lists; enter presses the marked button of a button row. The mouse works too: a click on a list row, a choice
or a button, a drag on a slider; the wheel moves the list under the pointer. Keys anywhere: `+`/`-` turn, `b`/`B`
brightness, `[`/`]` the brightness level, `c` click, `d` double click, `o` long press, `q` or ctrl-c quit.
`RGB_TUI_TRACE=<file>` logs every Set sent and State received. The port takes one client at a time. The ring is the
truth: the widgets follow the State it reports, so turning the real knob moves them too. `just tui` builds into
`build_tui/`, reusing the glaze the firmware build has already fetched; RTXUI is fetched into `build_tui/` itself.

## Building

```
just build-all     # debug, release, release_log, sanitize - warning-free
just flash release_log
just log release_log
```

The sibling checkouts it needs: `Kvasir_SDK`, `chip_atsamc21`, `kvasir_devices` (see the
justfile header for overriding them, and for the `chip_atsamc21` atsam_common symlink).

## Source

| File | What |
| --- | --- |
| `src/kvasir_config.hpp` | the RTT log backend and its ISR policy, the log clock (read by uc_log.hpp first) |
| `src/HWConfigCommon.hpp` | clock tree |
| `src/HWConfig.hpp` | pins, the three I2C configs, the CAN config |
| `src/ApplicationConfig.hpp` | the peripherals, the three buses and their drivers, the Startup list |
| `src/Ring.hpp` | the ring's wiring table, pixels, the frame of three select blocks |
| `src/Palette.hpp` | the palettes, gamma, brightness and night/normal mode |
| `src/Patterns.hpp` | the patterns and their compile-time tests |
| `src/Animator.hpp` | the lamp: settings, overlays, timing, what is kept over a power cycle; hardware-free |
| `src/Apps.hpp` | Spin, Timer, Clock, Stop the light, Simon; hardware-free |
| `src/Protocol.hpp` | the remote control's messages and framing; shared with `tui/` |
| `src/Remote.hpp` | the ring's end of the remote control, on the `control` duplex channel |
| `tui/` | the host's end: an RTXUI remote control, a fake ring (`fake_ring.cpp`) and the end-to-end test (`e2e_test.sh`, `just tui-test`) |
| `src/Ui.hpp` | the gestures (click, double click, press-and-turn), the knob's acceleration, the current budget, and which of lamp and apps has the ring |
| `src/DebugEncoder.hpp` | **debug**: records every EIC edge of the encoder; logged at trace level |
| `src/main.cpp` | the loop: input in, three drivers out, driver status to the log |

The LED driver is shared:
`kvasir_devices/src/kvasir/Devices/I2C/chips/Ktd2061.hpp`.

## What was dropped in the move to the new SDK

- **The CAN bootloader.** `src/bootloader.cpp`, the `release`/`bootloader` target pair and
  their linker templates were built on `Kvasir::Bootloader`, the `recreated_goon` IDL
  generator and aglio, none of which exist in the current SDK. The application is all that is
  built now. CAN0 is still configured and received frames are logged, so the transceiver can
  still be checked during bring-up.
- **`rgb_rotary.idl`.** It held `suntracer_pro` weather types, copied in from another project,
  and the header generated from it was included by nothing.
- **`.clangd`**, which pointed at `/home/dominic/repos/310_rgb_rotary`, a path that has not
  existed for years.

## License

MIT, see [LICENSE](LICENSE).
