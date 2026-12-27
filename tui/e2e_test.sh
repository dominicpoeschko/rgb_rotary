#!/usr/bin/env bash
# rgb_rotary_tui --dump and --render against rgb_rotary_fake (src/Protocol.hpp behind a unix
# socket): the Names and the State, every field as a Set and the State that answers it, the link
# going away and coming back by itself; then the screen (RTXUI, headless): its boxes, the number
# keys, Tab, the arrows and Enter, the knob's keys, clicks, the wheel, a slider drag, the pc knob's
# Input.
#
# No step waits for a time: each waits for the line that shows the state it needs (`--dump until=`,
# `--render until=`, waitLine on the fake's log of what it got), so a slow machine only takes longer.
# A line that never comes is a hang, ended by ctest's TIMEOUT; the "== step" lines say where.
# RTXUI_STRICT=1: a template or style RTXUI does not take aborts. (psu302's and jbc's tui/e2e_test.sh,
# the same rules.) A pattern repeats no multibyte character (`─+`): the tui's std::regex works on bytes,
# and grep does too outside a UTF-8 locale.
#
#   e2e_test.sh <rgb_rotary_fake> <rgb_rotary_tui> <work dir>
set -uo pipefail

fake=$1
tui=$2
work=$3
mkdir -p "$work"
sock=$work/duplex.0.sock
# a unix socket path holds 107 bytes
temp=""
if [ ${#sock} -gt 80 ]; then
    temp=$(mktemp -d)
    work=$temp
    sock=$work/duplex.0.sock
fi
log=$work/fake.log
: >"$log"

failures=0
fail() {
    echo "FAIL: $*"
    failures=$((failures + 1))
}
expect() { # <file> <extended regex> <what>
    grep -qE "$2" "$1" || fail "$3 (no /$2/ in $1)"
}

fakePid=""
startFake() {
    rm -f "$sock"
    "$fake" "$sock" >>"$log" 2>&1 &
    fakePid=$!
    until [ -S "$sock" ]; do sleep 0.05; done
}
stopFake() {
    [ -n "$fakePid" ] && kill "$fakePid" 2>/dev/null && wait "$fakePid" 2>/dev/null
    fakePid=""
}
cleanup() {
    stopFake
    [ -n "$temp" ] && [ $failures -eq 0 ] && rm -rf "$temp"
}
trap cleanup EXIT

lines() { wc -l <"$1" 2>/dev/null || echo 0; }
# <file> <extended regex> [N]: until a line of the (growing) file after its first N matches - N taken before the
# action whose effect is awaited, so a line from before it cannot answer for it
waitLine() {
    until tail -n "+$((${3:-0} + 1))" "$1" 2>/dev/null | grep -qE "$2"; do sleep 0.05; done
}
# <mark> <extended regex>...: each a command the fake got after the mark (its log)
got() {
    local mark=$1
    shift
    for line in "$@"; do waitLine "$log" "$line" "$mark"; done
}

# <mark> <extended regex> <n>: until n lines after the mark match
gotTimes() {
    until [ "$(tail -n "+$(($1 + 1))" "$log" | grep -cE "$2")" -ge "$3" ]; do sleep 0.05; done
}

dump() { # <out file> <args...>: exit code in $?
    local out=$1
    shift
    "$tui" --dump socket="$sock" "$@" >"$out" 2>&1
}
render() { # <out file> <args...>: the screen as text, exit code in $?
    local out=$1
    shift
    RTXUI_STRICT=1 "$tui" --render socket="$sock" 140x50 "$@" >"$out" 2>&1
}

echo "== no socket: says so, exit 1"
rm -f "$sock"
dump "$work/missing.txt"
[ $? -eq 1 ] || fail "exit code without a socket"
expect "$work/missing.txt" "cannot connect to" "the message without a socket"

echo "== a bad until=: exit 2"
dump "$work/regex.txt" until='('
[ $? -eq 2 ] || fail "exit code for until=("

startFake

echo "== Get: every Name, then the State"
dump "$work/get.txt" until='^name +edit +4/5 +auto$' \
    until='^state on=1 app=2 pattern=17 palette=3 speed=-3 brightness=9 auto=2 knob=1 edit=3 favourite=1 link=1 balance 200/180/150/120/230 mA=312 appState=1 appValue=125$'
[ $? -eq 0 ] || fail "exit code of the Get"
expect "$work/get.txt" "^link up$" "link up"
[ "$(grep -c '^name ' "$work/get.txt")" -eq 55 ] || fail "55 Names: 24 patterns, 9 palettes, 17 apps, 5 settings"
expect "$work/get.txt" "^name  pattern  23/24  pattern 23$" "a pattern's Name, its columns"
expect "$work/get.txt" "^name  app      15/17  pc knob$" "an app's Name"

echo "== every field: sent as a Set, the State says so"
mark=$(lines "$log")
dump "$work/set.txt" pattern=13 palette=4 speed=-5 brightness=6 auto=4 knob=2 app=5 on=0 favourite=0 link=0 \
    red=99 green=98 blue=97 greenfloor=96 bluefull=95 ramp=1 \
    until='^state on=0 app=5 pattern=13 palette=4 speed=-5 brightness=6 auto=4 knob=2 edit=3 favourite=0 link=0 balance 99/98/97/96/95 '
[ $? -eq 0 ] || fail "exit code of the Sets"
got "$mark" '^set field=0 value=13$' '^set field=2 value=-5$' '^set field=7 value=0$' '^set field=15 value=1$'

echo "== the link goes away and comes back by itself"
dump "$work/away.txt" until='^link up$' until='^link down$' until='^link up$' until='^state ' &
dumpPid=$!
waitLine "$work/away.txt" '^link up$'
mark=$(lines "$work/away.txt")
stopFake
waitLine "$work/away.txt" '^link down$' "$mark"
startFake
wait $dumpPid
[ $? -eq 0 ] || fail "exit code of the dump across the drop"
sed -n '/^link down$/,$p' "$work/away.txt" >"$work/away_after.txt"
expect "$work/away_after.txt" "^link up$" "connected again"
expect "$work/away_after.txt" "^name  app      16/17  dimmer$" "the Names asked for again"
expect "$work/away_after.txt" "^state on=1 app=2 pattern=17 " "the State of a ring just started"

echo "== the screen: the boxes with the ring's State, the columns kept"
render "$work/screen.txt" until='ON +312 mA$'
[ $? -eq 0 ] || fail "exit code of the render"
expect "$work/screen.txt" "^ rgb_rotary · ✔ connected · .*duplex.0.sock +ON +312 mA$" "the head"
expect "$work/screen.txt" "─ the ring ─" "the ring's box"
expect "$work/screen.txt" "│ showing  timer   timer running, 2:05 left +│" "what the app shows"
expect "$work/screen.txt" "│ lamp     pattern 17 / palette 3   \(favourite kept\) +│" "the lamp"
expect "$work/screen.txt" "│ knob now edits brightness +│" "what the knob edits"
expect "$work/screen.txt" "─ 1 pattern ─.*─ 2 palette ─.*─ 3 app ─" "the three lists"
expect "$work/screen.txt" "│ pattern 17 " "the chosen pattern's row"
expect "$work/screen.txt" "│ palette 3 " "the chosen palette's row"
expect "$work/screen.txt" "│ stop the light " "an app's row"
expect "$work/screen.txt" "─ +-3 +│$" "the speed"
expect "$work/screen.txt" "○ off   ○ 10 s   ◉ 30 s   ○ 2 min   ○ 10 min" "auto cycle"
expect "$work/screen.txt" "○ no acceleration   ◉ gentle   ○ medium   ○ strong" "knob acceleration"
expect "$work/screen.txt" "○ independent   ◉ palette follows pattern" "pattern and palette"
expect "$work/screen.txt" "○ 5 ms   ○ 10 ms   ○ 20 ms   ◉ 40 ms   ○ 80 ms" "the ramp"
expect "$work/screen.txt" "─ w white balance   \(up/down: which, left/right: value, \[ and \]: brightness level 9\) ─" \
    "the white balance's title"
expect "$work/screen.txt" "│ red at FULL brightness \(lower = less red up there\)   .*─ +200 +│" "a white balance row"
expect "$work/screen.txt" "│ blue at true FULL current \(few LEDs, level 15\)       .*─ +230 +│" "the last one"
expect "$work/screen.txt" "│  << turn   turn >>   click   double click   long press +│" "the knob's buttons"
expect "$work/screen.txt" "│  on   off   keep favourite   forget favourite   refresh +│" "the other buttons"
expect "$work/screen.txt" "^ 0-9 / tab panel   arrows move   enter choose   \+/- turn knob   b/B brightness   c click   d double   o long press   q quit$" \
    "the keys"

echo "== the screen: number keys, Tab and the arrows choose, and each choice is sent at once"
mark=$(lines "$log")
render "$work/keys.txt" until='ON' keys='2\e[B' until='/ palette 4 ' keys='\t\e[B' until='│ showing  clock ' \
    keys='4\e[C' until='─ +-2 +│' keys='w\e[B\e[B\e[D' until='─ +149 +│' keys=']' until='brightness level 10\)'
[ $? -eq 0 ] || fail "exit code of the keys"
got "$mark" '^set field=1 value=4$' '^set field=6 value=3$' '^set field=2 value=-2$' '^set field=12 value=149$' \
    '^set field=3 value=10$'

echo "== the screen: the knob's and the button's keys, Enter on a button row"
mark=$(lines "$log")
render "$work/knob.txt" until='ON' keys='+-BbcdoX' keys='9\e[C\e[C\r' keys='8\e[C\r'
[ $? -eq 0 ] || fail "exit code of the knob's keys"
got "$mark" '^turn steps=1 held=0$' '^turn steps=-1 held=0$' '^turn steps=1 held=1$' '^turn steps=-1 held=1$' \
    '^press button=0$' '^press button=1$' '^press button=2$' '^set field=8 value=1$'
gotTimes "$mark" '^turn steps=' 5 # the >> button's turn is the last command
[ "$(tail -n "+$((mark + 1))" "$log" | grep -c '^turn steps=')" -eq 5 ] || fail "four turn keys and >>: five turns"

echo "== the screen: clicks on a list row, a choice, buttons"
stopFake
startFake
mark=$(lines "$log")
render "$work/clicks.txt" until='ON' click='palette 6' until='/ palette 6 ' click='10 min' until='◉ 10 min' \
    click='forget favourite' until='│ lamp     pattern 17 / palette 6 +│' click='refresh'
[ $? -eq 0 ] || fail "exit code of the clicks"
got "$mark" '^set field=1 value=6$' '^set field=4 value=4$' '^set field=8 value=0$'
gotTimes "$mark" '^get names=1$' 2 # one when the render connects, one from refresh

echo "== the screen: the wheel moves the list under the pointer, a drag on a slider sends every value"
stopFake
startFake
mark=$(lines "$log")
render "$work/mouse.txt" until='ON' keys='\e[<65;10;15M' until='│ lamp     pattern 18 / ' keys='\e[<64;100;15M' \
    until='│ showing  spin ' keys='\e[<0;120;23M\e[<32;100;23M\e[<0;90;23m' until='─ +3 +│$'
[ $? -eq 0 ] || fail "exit code of the mouse"
got "$mark" '^set field=0 value=18$' '^set field=6 value=1$' '^set field=2 value=7$' '^set field=2 value=4$' \
    '^set field=2 value=3$'

echo "== the screen: the pc knob app's Input"
dump "$work/pcknob_app.txt" app=15 until='^state .* app=15 '
# each Input is the last turn: a click alone says 0 steps (Model::take)
render "$work/pcknob.txt" until='│ showing  pc knob ' keys='+' until='│ showing  pc knob   gauge 49 %, last turn 1, clicks 0 ' \
    keys='c' until='│ showing  pc knob   gauge 49 %, last turn 0, clicks 1 '
[ $? -eq 0 ] || fail "exit code of the pc knob"

echo "== the screen without --render: RTXUI_HEADLESS draws the first frame, q quits"
printf 'q' | RTXUI_STRICT=1 RTXUI_HEADLESS=140x50 "$tui" "$sock" >"$work/headless.txt" 2>&1
[ $? -eq 0 ] || fail "exit code of the headless screen"
expect "$work/headless.txt" "^ rgb_rotary · " "the headless screen's head"
expect "$work/headless.txt" "─ 9 more ─" "the headless screen's last box"

stopFake

echo "== the screen without a ring: says so, exit 1"
RTXUI_STRICT=1 "$tui" --render socket="$work/none.sock" 140x40 >"$work/none.txt" 2>&1
[ $? -eq 1 ] || fail "exit code of a render without a socket"
expect "$work/none.txt" "✘ NOT CONNECTED" "the head without a socket"
expect "$work/none.txt" "no ring: not connected to .*none.sock - is \`just log\` running" "the ring's box without a socket"

if [ $failures -ne 0 ]; then
    echo "$failures FAILED - the outputs are in $work"
    exit 1
fi
echo "all passed"
