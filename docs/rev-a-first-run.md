# Rev A, board 0012: first power and first runs on a car

2026-12-20. One board, one car (2018 Leaf SL, ZE1, comma's Nissan A harness).
Firmware `leaf_gw_board` built from `1929952`. The comma ran its usual
software (a sunnypilot build without the leaf-gw patches), so the gateway only
forwarded: it never substituted a request.

**Not the checklist's order.** [`BRINGUP.md`](../backends/panda/BRINGUP.md)
says bench first, all steps. Here steps 1 to 3 were done on the bench and the
board then went straight into the owner's test car, parked first. Steps 4 to 7
(heartbeat and engage with CAN adapters, the coil self-test on a scope, the
forced faults, the watchdog) have not been run on any board. The checklist's
order still stands for the other boards and before anything beyond forwarding.

## Bench

| step | check | result |
|---|---|---|
| 1 | J1-9 ↔ J1-8 and J1-11 ↔ J1-7 through the relays' NC contacts | continuous |
| 1 | J2-9 and J2-11 | connect to nothing (not to their neighbours, not to J1-9 / J1-11) |
| 1 | GND against every J1 and J2 pin | only the GND pins |
| 1 | `5V IGN`, `5V SYS`, `VIN` pads against GND | no short |
| 1 | pass-throughs J1-n ↔ J2-n (4, 6, 16, 18 checked) | continuous |
| 3 | ROM DFU over USB-C, DFU button held | enumerates as `0483:df11`; both images written |
| 2 | 12 V on J1 pin 2, GND on pin 1 | 24 mA; PWR on; STAT 1 Hz; relays silent |
| 2 | +5V_IGN / +5V_SYS / +3V3 | 5.28 V / 4.99 V / 3.29 V |

DFU enumerating also shows the 8 MHz crystal starts (the ROM needs it for
USB). Two of the first three USB cables tried carried no data.

## On the car, parked

Board between the car-harness cable (J1) and the harness box (J2, through a
stock cable with all 18 positions wired; see `hardware/board/ORDER.md`).

- No LEDs until the car is on. Then PWR on and STAT solid within about a
  second, with no slow-blink phase to see: `ENGAGED`.
- No warnings on the dash, at start or after.
- Read from the comma's `can` stream: heartbeat `0x5FF` on bus 2 at 50 Hz with
  status `01` (`INLINE`) in every frame; on bus 1 (Chassis CAN 2 as the car
  receives it, so after the gateway) `0x2B0` and `0x1C3` at 99.9 Hz with no
  step missing in their rolling counters over 30 s (2,997 frames each), and
  `0x288`, `0x28E`, `0x28F` at 50 Hz.
- Car off and on again: `ENGAGED` again, same readings.
- The panda forwards `0x5FF` to the car side of V-CAN as well. Nothing reacted
  to it.

## Driving

A recorder on the comma wrote one line a second: frame counts and counter
steps for `0x2B0` / `0x1C3` on bus 1, the heartbeat status, and what the
requests carried.

| | drive 1 | drive 2 |
|---|---:|---:|
| seconds recorded / moving | 322 / 224 | 494 / 359 |
| top speed, km/h | 49 | 57 |
| `0x2B0` and `0x1C3` frames, each | 32,347 | 49,616 |
| rolling-counter steps missed | 0 | 0 |
| seconds with under 90 frames of either | 0 | 0 |
| heartbeat `INLINE` | every second | every second |
| seconds with ICC active | 0 | 154 |
| seconds with a friction request | 0 | 16 |

Drive 1 was without ProPILOT's cruise, so every request was the stock idle
frame. Drive 2 used it, following traffic:

- the 16 friction-request seconds were all with the driver's foot off the
  brake, peak pressure 719, including a 3 s hold at a standstill behind a car;
- in all 16, `0x1C3` byte 5 bit 2 was set and the stop lamp status
  (`0x35D` byte 4 bit 4) was on, as in the fleet logs
  ([`adas-silence-notes.md`](adas-silence-notes.md));
- the driver saw no warning and nothing odd.

Strongest stock acceleration request by speed in drive 2 (lower T is more
acceleration; openpilot's limit is T 2272):

| speed, km/h | seconds active | lowest T |
|---|---:|---:|
| 1–10 | 14 | 2350 |
| 11–22 | 20 | 2138 |
| 23–40 | 46 | 2211 |
| 41+ | 71 | 2291 |

## First engagement with longitudinal on

Same day, a second comma with the zoompilot build
([`openpilot/zoompilot`](../openpilot/zoompilot/README.md)), alpha longitudinal
enabled. Parked first: panda in the Nissan mode with the longitudinal flag,
rx checks valid, openpilot sending inactive `0x2B0` / `0x1C3` at 100 Hz, the
heartbeat `INLINE` without `OP_ACTIVE`, Chassis CAN unchanged.

Then one engagement of 16 s at about 32 km/h on an empty street, recorded at
5 Hz (what openpilot sent, what came out of the gateway):

- openpilot asked for T about 2396 (mild acceleration) throughout;
- the car received stock's own request, T 2550–2575, in all but two samples:
  stock ICC was driving;
- in those two samples stock's request had dipped under the gateway's
  "zero acceleration" line (T 2530), so the rule of the day sent openpilot's
  value instead: 2537 → 2394 → 2536, and later 2547 → 2368, a jump of 150 to
  180 counts in one frame;
- 0.2 s after the second jump stock ICC went inactive and openpilot
  disengaged with it. The driver had just pressed speed-up; there was no dash
  warning and no openpilot event. Whether the jump caused it is not known;
- no counter step was missed, and the heartbeat showed `OP_ACTIVE` throughout.

The rule then was: stock wins if it is decelerating (above the zero line) and
asks for more than openpilot. Stock holds a speed at about T 2560, on that
line, so the winner flipped with noise. The rule now (`leaf_arb_command`):
whichever asks for more slowing goes out, with no line. The larger of two
smooth requests cannot jump, and replaying this engagement through it forwards
every stock frame untouched. The cost is stated in the READMEs: openpilot can
only add slowing. Letting openpilot accelerate while stock ICC is engaged is a
separate experiment (does ICC tolerate a car that doesn't follow it?), with a
rate-limited handover.

Board 0012 was reflashed with the new rule.

## Second engagement, with the new rule

One engagement of 19 s, 32 to 39 km/h, same street. Three speed-up presses
worked: stock accelerated, openpilot's request (T about 2370) stayed below
stock's and never went out, and nothing jumped. Then the driving model asked
to slow, with no input from the driver, and cruise dropped out. No warning.

From the comma's own full-rate log (times relative to stock ICC going
inactive):

| time | what |
|---|---|
| before −200 ms | the wire carries stock's request, ramping 2531 → 2548 |
| −190 ms | openpilot's request (2583) passes stock's: the gateway starts substituting. The wire carries openpilot's 2583, 2603, 2600, 2594 for the next 19 frames |
| −190 to 0 ms | `0x180` (what the VCM reports acting on) climbs from 2540 to 2581, following the wire |
| 0 ms | the ADAS unit drops cruise: `0x2B0` inactive, `CRUISE_STATE` (`0x30F`, ADAS side) byte 0 `08` → `01` → `00`, `0x28F` byte 2 `44` → `04` |
| +13 ms | openpilot's frames go inactive: it followed the ADAS unit, it did not lead |

No cancel button was pressed or sent, and `0x288` / `0x28E` / `0x28F` showed
nothing before 0 ms. So twice now (the first engagement's drop-out has the same
shape) stock ICC has cancelled about 0.2 s after the gateway began sending a
request that wasn't its own.

The likeliest reason: the ADAS unit checks that the VCM is acting on what it
asked for. `0x180` follows the `0x2B0` request by about 160 ms, and the cancel
came 190 ms after the substitution began, which is that lag plus a few frames.
Vehicle motion can't be it: 35 counts is about 0.02 m/s², invisible in 0.2 s.
This is an inference from timing, not a decoded check.

(Later drives ruled `0x180` out and found the frame that is checked: see
"What cancels ICC" below.)

**What it means.** With the stock ADAS unit live, the gateway cannot hold a
`0x2B0` request different from stock's for more than about 0.2 s, in either
direction. That is the core of the design, so it needs one of:

- the ADAS unit not seeing the difference: the comma's panda sits inline on
  V-CAN between the car and the ADAS unit and could rewrite `0x180` on its way
  there, if the gateway told it stock's own request. That hides the powertrain's
  real echo from the ADAS unit, which is a safety trade of its own;
- finding out whether a friction request (`0x1C3`) is checked the same way; if
  not, openpilot could still add braking through it;
- steering stock ICC through its own inputs (set speed by spoofed buttons,
  which sunnypilot's ICBM already does on the Leaf) instead of replacing its
  requests. That needs no gateway.

None of these is tried.

**A side finding.** Byte 7 of `0x2B0` is not a constant: in active frames its
top two bits take all four values, with their inverse in the low two bits.
Across consecutive stock frames the value T − aux/4 ramps smoothly where T alone
steps, so they are two more low-order bits of the request (14 bits in all).
The brake marker always has aux 2, inactive frames aux 0. The gateway writes
aux 0 when it substitutes, a quarter-count of resolution lost, and not a
format error.

## Friction channel alone

A third run asked only the second question above. A temporary hook in the
Leaf car controller (not in any patch set, and removed afterwards) left
`0x2B0` at stock's value and put a friction request of 80 on `0x1C3` while the
distance button was held. With stock ICC engaged at 38.7 km/h, three presses
gave 2.3 s of substitution in all (`gwrec5.log`).

- **Stock ICC stayed engaged**, through the pulse and for the 20 s after it.
  Whatever cancels ICC on a changed `0x2B0` does not watch `0x1C3`.
- **The car braked**: 38.66 to 37.34 km/h, about 0.16 m/s². Stock held its own
  request at T 2544 for the length of the pulse.
- **The stop lamps stayed dark.** The lamp status bit (`0x35D` byte 4 bit 4)
  read 0 throughout, although the substituted frames carried the brake-mode
  bit that stock's lamp status follows by 70 ms. When stock braked by itself
  16 s later the bit came on within 0.2 s. So the lamps are not driven from
  the CAN request; the likely path is the ADAS unit's own relay output, which
  the gateway cannot reach. Braking added through the gateway is unlit on
  this board.

**openpilot's car process then crashed**, at the first stop. Stock ICC brought
the car to rest; openpilot's planner entered its stopping state, and the Leaf
controller read `CarParams.vEgoStopping`, which is a deprecated field on the
mainline, sunnypilot and zoompilot bases and raises when read. openpilot
alarmed (communication issue, process not running). The gateway saw
openpilot's frames stop and dropped OP_ACTIVE within 0.1 s, so stock's frames
went through untouched: the fail-open path, exercised on a car for the first
time, though not by design. The three patch sets now carry the threshold as
a constant, with a test that fails on the old code. The older bases
(StarPilot, RetroPilot, FlowPilot, phr00t) still have the field live.

This log also has the first counter gaps of any run, three of them: two in
the first 0.1 s after the bus woke (no frames before it) and one 6.4 s later,
all parked, before any engagement. They look like the ADAS unit starting up
with the recorder already running, which no earlier log covers; that is not
confirmed.

## What cancels ICC: the request's copy on V-CAN

The second engagement left an inference: the ADAS unit drops ICC because the
`0x180` echo stops matching its request. Three more drives tested that from the
other side, with the gateway only forwarding and openpilot longitudinal off. A
temporary hook in the comma's panda (not in any patch set, removed afterwards)
altered one frame in the copy the panda forwards to the ADAS unit, for a few
seconds after a tap of the follow-distance button. The car side kept the real
frame.

**It is not `0x180`.** Nine windows of about 3 s each gave the ADAS unit an
echo that read as the idle request, while it was asking for anything from
T 2357 to T 2838 (`echorec3.log`). ICC stayed engaged through every window and
its requests carried on as usual.

**`0x2F9` carries the request back.** A scan of that drive for anything on the
three buses that follows T found one frame: `0x2F9`, on panda bus 0 (the car
side of V-CAN), 2 bytes at 50 Hz. Its top 12 bits are 4093 − T of the `0x2B0`
request about 50 ms earlier (fit −0.9993·T + 4093.4, RMSE 3 counts over 3,384
active frames; correlation −1.000), and 1500 when the request is the idle
2595. The low nibble moves smoothly with it. Something on the car side relays
the Chassis CAN request onto V-CAN; which unit is not established.

**The ADAS unit compares it with what it sent.** With the hook clearing two
bits of that value in the ADAS unit's copy (so it read 64 or 96 counts more
decelerating than the request), ICC cancelled in all three windows where the
copy differed, 0.18, 0.17 and 0.19 s after the first altered frame
(`echorec4.log`): once in steady cruise, once while braking at T 2837 and
once while accelerating at T 2349. Two earlier taps in the same drive changed
nothing, because those bits were already clear, and ICC stayed engaged. The
0.19 s matches the second engagement, where the gateway's substitution made
the real `0x2F9` differ.

So the gateway can hold a different `0x2B0` request only if the ADAS unit's
copy of `0x2F9` keeps carrying the ADAS unit's own request. The comma's panda
is the only thing between the two; it would need the stock request from the
gateway, and a rule that builds the frame, since the forwarding hook used here
can only clear bits. It hides from the ADAS unit that its request
is not the one being relayed, which is what substitution means, and the
tolerance of the check (below 64 counts, above the few counts of ordinary
jitter) and its exact timing are not measured.

**The frame, exactly.** `0x2F9` is the inverted-T field of a `0x2B0` frame
(byte 1 high nibble, byte 0) followed by that frame's counter nibble, taken
from every second request frame, 0 to 2 frames back. That holds for 119,943
of 119,976 `0x2F9` frames in 40 stock logs; the other 33 sit where a log's
`0x2B0` stalls.

**What is built on it, not yet driven.** The gateway's third port is on the
ADAS unit's side of V-CAN, so it sends the copy itself: while valid openpilot
commands arrive it emits `0x2F9` from each second stock request and sets a
`MIRROR` bit in its heartbeat, and the comma's panda stops forwarding the
car's copy for as long as a heartbeat no older than 100 ms says so. The bit
goes out before the first copy and is cleared after the last. Host tests
cover the encoding against log frames, the cadence and the hand-over; panda's
side is in the zoompilot patch set only.

## Third engagement: substitution held

With the request copy in place (gateway firmware and the zoompilot patch
above), parked first: with openpilot longitudinal on, the heartbeat showed
`INLINE` and `MIRROR`, the gateway's `0x2F9` arrived at 50 Hz, panda forwarded
none of the car's, and no 50 ms tick had both or neither. Then two
engagements (`gwrec6.log`, 20 Hz):

- **67 s engaged, then 14 s**, with no counter gaps and never two copies.
- For the first 55 s openpilot asked for slightly more acceleration than stock
  (T about 2396 against 2520 to 2560). Stock's request went to the car: the
  rule only lets openpilot add slowing.
- **From 326 s openpilot asked for more slowing than stock and the gateway
  carried it for 11 s**: T 2670 to 2777 on the wire while the ADAS unit's own
  request, which only it and the gateway saw, ran down to 2057, 722 counts
  away. The car slowed from 38 to 23 km/h. **ICC stayed engaged throughout**,
  where the second engagement lost it in 0.19 s.
- openpilot was slowing for cars stopped at a stop sign, which stock ICC was
  not doing: it does what a button-only approach cannot. It asked for regen
  only (no friction request), about 0.75 m/s², and the driver judged that
  would not stop the car in time and braked, which ended the engagement at
  22.8 km/h.

**A hazard this exposes.** While openpilot holds the car slower than ICC's set
speed, ICC's own request winds up to full acceleration (T 2057 here). While
openpilot is active the car gets openpilot's request, so nothing happens; but
if openpilot stops commanding with ICC still engaged (it disengages alone,
its process dies, its frames go stale), the gateway would pass stock's
request in one step. The gateway now hands back gradually instead: slowing
is dropped at once, and from the idle request the wire moves toward stock's
request for acceleration by one count per frame (100 counts/s, the 90th
percentile of stock's own moves toward acceleration over 100 ms in 60 fleet
logs), only while ICC is active. A stock request at or above idle, the brake
marker and an ICC that has switched off pass at once. It keeps sending the
request copy meanwhile.

## Fourth drive: openpilot stops the car

Same setup, gateway firmware with the first version of the hand-back
(`gwrec7.log`). One engagement of 126 s, no counter gaps, never two request
copies, ICC engaged throughout.

- **The gateway carried openpilot's request for 105 s**, up to 1358 counts
  from stock's.
- **openpilot brought the car to a stop three times**, with friction:
  pressure up to 195 while slowing from 28 km/h, then 659 held at standstill
  under the brake marker. Stock ICC was asking for acceleration (T 2057) or
  holding 2475 meanwhile.
- **The stop lamps were dark for all of it**: 0 of the 152 samples with a
  friction request above 1 km/h had the lamp status bit. It came on only at
  the third stop, once stock ICC itself went to its brake marker and hold.
  As the friction-channel run predicted; it rules this out on the road
  until the board can light the lamps.
- **The first hand-back was wrong.** At the first stop the driver pressed the
  accelerator, openpilot went inactive, and the gateway stepped down from the
  3415 brake marker one count per frame. The marker is not a point on the
  scale, so the car was asked for strong regen for 6 s (the echo read 2700
  to 2760) and slowed from 8 to 3 km/h after the driver lifted. Fixed as
  described above: slowing now goes at once. That fix is host-tested against
  this case and not driven.
- **A malfunction warning at the end** (a general one; steering kept
  working, and it clears with a restart). At the third stop stock ICC took
  its own standstill hold, then about 3 s later its frames went inactive and
  its status byte (`0x30F` byte 0) left 8 for 24, then 40. For the next 8 s
  the gateway kept openpilot's brake hold (marker, pressure 659) on the wire
  over stock's inactive frames, until ICC switched off. The gateway now
  substitutes nothing while the ADAS unit's `0x2B0` is inactive.

**What the frames show about that warning** (route log, times from the status
byte's 8 to 24 step):

| when | what |
|---|---|
| −10 ms | `0x28F` byte 2 `44` to `04` on Chassis CAN. That bit (byte 2 bit 6) is set in 99.7 % of frames with ICC active and never with it inactive on 30 stock logs; here it clears one frame before the ADAS unit's own status changes, so it reads as the car side leaving ICC control, about 3 s into stock's standstill hold |
| 0 | ADAS status byte 8 to 24; stock's friction request ends. openpilot's hold (marker, 659) was already on the wire and stays, with no reaction |
| +1.94 s | openpilot releases; the wire carries stock's inactive idle frame |
| +5.849 s | openpilot asks to hold again; the gateway puts an ACTIVE marker frame and pressure 659 on the wire over stock's inactive ones |
| +5.869 s | `0x239` byte 2 changes (car side, V-CAN), 20 ms later |
| +6.62 s | `0x4CC` (the dash message frame) changes: the warning |
| +7.9 s | ICC off |

So the car side keeps its own record of whether ICC is in control, and a
request that goes active while it is not is treated as a fault within one
frame. A hold that was already active when the car left ICC control drew no
reaction for 1.9 s. Substituting with ICC off is therefore not a way to drive
the car without ICC; the guard above is the right behaviour, and openpilot
needs to stop commanding (and resume through ICC's own resume) when the status
byte leaves 8.

## Fifth drive: ICC's low-speed cutoff

With the guard and the corrected hand-back (`gwrec8.log`): 102 s engaged,
45 s of substitution, no gaps, no warning. ICC cancelled itself three times
at 23.0 km/h (22.99, 23.01, 23.08) while openpilot was slowing for stop signs
with nothing ahead, and the third engagement's end was at 22.8 km/h too. On
the fourth drive the car passed through that speed to a stop three times
with ICC engaged, apparently with a vehicle ahead. That is stock ICC's own
limit without a lead; openpilot follows ICC's engagement, so it ends there.

## What this shows, and what it doesn't

Shown, on this board and this car: the supply path and rails, the relays
engaging and releasing with the ignition, the coil self-test and bypass probe
passing, all three transceivers, and forwarding that keeps every `0x2B0` and
`0x1C3` frame in order at 100 Hz, including real ICC acceleration, braking
and hold requests.

Not shown: openpilot's friction request carried on a car beyond the 2.3 s pulse;
any fault path but the loss of openpilot's frames; the TPS3828 dropping the relays when the MCU stops; the
0.4 ms coil pulses leaving the contacts still; termination measured on the
split bus; anything on the other boards.
