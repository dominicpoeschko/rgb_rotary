# rgb_rotary: lab notebook for Claude

The 31-LED ring (3x KTD2061) on an ATSAMC21E17A with a rotary encoder, on the network J-Link. `README.md` is the
firmware's own documentation.

**This project's half of the lab notebook: what is only true here goes in here, in the same turn; short, dated,
concrete.** What holds for the whole bench or any firmware (kvasir_bench.py, printer, RTT, libraries, general traps and
techniques) goes to the `kvasir-*` skill that the routing table of `../CLAUDE.md` names - load the skill for the area
before flashing or debugging here.

## Flashing, logging and the remote

- (2026-09-18) dominic keeps `just log` open himself: read the newest `rgb_rotary/build/rtt_log/release_log/*.rttlog`
  instead of starting a printer. Written in bursts, can lag a minute or two - for "did it happen" wait on the file
  (`until grep -q ...; do sleep 3; done`), for timing trust `uc_time`, not the receive time.
- `just flash` with that printer attached fails about every other time with J-Link "Unspecified error -1": run it
  again (`just flash || just flash`). After a flash the printer needs 20-50 s before lines appear. Once (2026-09-19)
  JLinkExe hung ten minutes instead of failing, while another JLinkExe (RP2040 reset, another session) ran: `timeout
  120 just flash`, kill the stale JLinkExe, run again.
- Remote control: the printer bridges the firmware's uc_log duplex channel `control` to
  `build/rtt_log/<variant>/duplex.0.sock` (ONE client at a time; TCP 34600 until 2026-09-19 - a printer from before
  that needs the tui started as `rgb_rotary_tui 127.0.0.1`). `rgb_rotary/build_tui/rgb_rotary_tui --dump field=value
  ...` sets and prints the ring's State without a screen. **The tui is RTXUI v0.1.5 since 2026-11-24, v0.1.4 since 2026-11-07** (FTXUI before):
  `RTXUI_STRICT=1 RTXUI_HEADLESS=140x50 build_tui/rgb_rotary_tui /x.sock </dev/null` prints the screen as text (no
  data: it draws before the link's first report); with data, in a tmux server of your own (`tmux -L <name>
  new-session -d -s x -x 140 -y 50 <tui> <sock>`, `send-keys` 0.3 s apart worked, `capture-pane -p`; `-e` into
  plans/rtxui_window/bench/tmux_shot.py for colours; clicks and the wheel as SGR bytes in cells, `send-keys -l
  $'\e[<0;x;yM'` / `m`, wheel `<64`/`<65`). Changed protocol structs: dominic's open tui is stale AND holds the port -
  ask him to quit it.
- **Without a board: `just tui-test`** (2026-11-07; tui/e2e_test.sh, ctest `tui_e2e`, ~13 s, TIMEOUT 120): against
  `build_tui/rgb_rotary_fake <sock>` (tui/fake_ring.cpp: Protocol.hpp behind a unix socket, not the firmware - every Set
  taken as it is, the pc knob app's Turn / click back as an Input; it logs each command as a line). The tui's `--dump
  [field=value ...] [socket=PATH] [until=REGEX ...]` prints `link up` / `link down` too and with until= has no time
  limit; `--render [socket=PATH] [WxH] [until=REGEX | keys=TEXT | click=TEXT ...]` is a HeadlessScreen against the live
  link (`until=` waits for a SCREEN line, `keys=` takes SGR mouse bytes: the wheel, a slider drag). Covered: the Names
  and State, all 16 fields, the link dropping and coming back, the screen's boxes and columns, number keys, Tab, arrows,
  Enter on a button row, the knob keys, clicks on rows, choices and buttons, the wheel, a slider drag, the pc knob's
  Input. A deliberate fault (`white-space: pre` off `.line`) failed it on the shifted columns. CI:
  `.github/workflows/ci.yml` (2026-11-07; clang++ and g++, warnings as errors) - the remote is dominicp.de, so it runs
  only where that host runs GitHub-style workflows; the tui tree builds and passes alone (lone copy, empty HOME, no
  LANG; clang and g++). `socket=x.sock` becomes `./x.sock` (the Link takes a name without `/` for a TCP host); a path
  over 107 bytes is refused without a word (NOT CONNECTED) - the script falls back to `mktemp -d`. A click alone in the
  pc knob app shows "last turn 0": the Model takes each Input's steps as the last turn.
- **The core clock is chip_atsamc21's `Clocks::Sam::Tree` since 2026-10-25** (refactor step 142 P2), as psu_hmi's:
  same registers, RWS (NVMCTRL.CTRLB) written after CLKRDY instead of before; readback owed (sam_board_runs.md 142 P2).

## The ring

- **"Reset cause: por" is the supply, not the firmware** (2026-09-18). The ring can ask for 2.2 A; a step to ~750 mA
  (whole ring one colour, full brightness) browns the board out every time, and `VTref=0.000V` on the next flash is
  the same event. `Ui::CurrentBudget` (400 mA) is for that - check the `mA` in the log's state lines before suspecting
  code.
- White balance (2026-09-18): the red gain must fall with the LED CURRENT (flat to ~10 % of full scale, then ~58/255
  per doubling), not with supply load - two lone white LEDs at full current were as reddish as a full ring.
  `Palette::Balance` holds the fitted curve.
- KTD2061 fade engine (2026-09-19): (1) a big brightness jump keeps the channels' OLD proportions for most of the fade,
  which a current-dependent white balance shows as a mid-fade colour shift: walk the level in small steps on the ms31 rate.
  (2) Night <-> normal mode and the current codes are two writes: mode first on the way up heads for 16x the current
  until the codes arrive (a visible flash) - always send the dimming write first and hold the other back until
  `pending<W>()` is false.
- **The main loop runs the three I2C masters' own `turn()` since 2026-11-07** (`I2C1/2/3::turn()` before
  `bus1..3.turn()`, src/main.cpp): nothing ran them before (no `Hook::MainLoop` here), so a request queued in a NAK's
  1 ms settle waited for the engine's 2 s timeout, and no transfer timeout, stuck-SDA recovery or dead-bus watch ran -
  a stuck bus stayed stuck (kvasir-libs/queued-masters.md). Built warning-free (all four); run owed: the drivers' first
  status lines, no `no answer from the bus`, no timeout (sam_board_runs.md "queued I2C master turn").
