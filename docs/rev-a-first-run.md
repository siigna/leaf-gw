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
- **No stop-lamp indication.** The lamp status bit (`0x35D` byte 4 bit 4)
  read 0 throughout, although the substituted frames carried the brake-mode
  bit that stock's lamp status follows by 70 ms. When stock braked by itself
  16 s later the bit came on within 0.2 s. The substituted request alone
  did not produce the stock lamp indication. Treat this braking as unlit.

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
- Approaching stopped traffic at a stop sign, openpilot asked for regen only.
  The driver braked, but **after** ICC dropped out, not to end the engagement.

**Full-rate replay of the first release** (third drive, segment 2). Time zero
is the first `0x30F` byte 0 change from 8 to 0, at 23.18 km/h from the rear
wheels. Times are cereal event times, not precise wire arrival times.

| Relative time | Observation |
|---|---|
| Last 14 s before release | All 280 valid plans chose `e2e`; none set `shouldStop`. Only 18 had `hasLead`, the last lead-one detection about 0.84 s before release. This is openpilot's view, not the stock radar's. |
| Before release | Minimum plan target and minimum active actuator command both −0.7535 m/s². Peak T 2779 sent and observed on the wire. All 1,400 sent and 1,397 observed pressure requests in that window were zero. |
| +6.5 ms | `carControl.longActive` false. |
| +10 ms / +14 ms | `0x28F` control flag clears; openpilot sends its first inactive `0x2B0`. |
| +110 ms | First plan below −0.78 m/s², from `cruise`. The model's own desired acceleration first crosses that threshold at +355 ms. Control was already inactive. |
| +910 ms | First pedal indication (`0x239` byte 4 bit 5). |
| +940 ms | Car-side `0x2B0` becomes inactive. |

The controller selects friction below −0.78 m/s² or in the stopping state.
Neither happened while active. There was no friction request for the gateway
to drop. This timing fits the fifth drive's low-speed release; it doesn't
establish the stock unit's reason or predict what an engaged planner would
have done after release.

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
- **No stop-lamp indication**: 0 of the 152 samples with a
  friction request above 1 km/h had the lamp status bit. It came on only at
  the third stop, once stock ICC itself went to its brake marker and hold.
  Full-rate replay found 838 car-side `0x1C3` frames above 1 km/h with
  positive requested pressure and no pedal. All had brake mode set, none
  had a lamp indication (also 0/821 with lamp data at most 100 ms old).
  These are repeated samples, not independent stops. Treat braking as unlit.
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
  its status byte (`0x30F` byte 0) left 8 for 24, then 40. Over the next 8 s
  openpilot maintained, released and reapplied a hold while stock was
  inactive. The gateway now
  substitutes nothing while the ADAS unit's `0x2B0` is inactive.

### Stop, restart and stop again with ICC still controlling

Full-rate replay across segments 4 and 5 shows a pedal-free restart before
the warning. The first two departures from standstill had accelerator input;
this one did not. Times below are relative to the first zero rear wheel speed
in this cycle, rounded to 10 ms.

| Time | Observation |
|---|---|
| 0 | Stopped. The planner had just set `shouldStop`. |
| +7.63 s | Planner clears `shouldStop`. |
| +7.67 s | Wire pressure request drops from 659 to zero. T leaves the brake marker for 2409; the stock request copy reads 2280. |
| +8.68 s | First nonzero rear wheel speed. Speed peaks at 17.13 km/h. |
| +21.24 s | Rear wheel speed returns to zero. Stock ICC requested friction just before this stop. |
| +24.27 s | Stock status changes from 8 to 24. The warning sequence below follows. |

In the 31 s ending at that status change all 309 status samples were 8.
All 1,550 car-side `0x239` frames showed zero accelerator, no brake and no
SET/RES. No openpilot RES request was recorded. Stock ICC was already asking
for propulsion during the gateway hold. Releasing that hold allowed motion;
this is **not** a restart from stock status 24.

Offline replay through the local zoompilot patch with recorded CAN and
`carControl` inputs kept output active for the 3,100 ticks before status 24
and inactive for the following 100. This checks the controller, not a live
closed-loop restart. The local telemetry video `fourth-stop-go.mp4` starts
6.73 s before the first stop in the table.

### Why the first two stops did not restart unaided

At the first stop the planner cleared `shouldStop` twice for one update
each, 400 ms apart. At the second it did so once. Each time the controller
briefly left `stopping`, the wire pressure request dropped to zero for
40–50 ms, then the hold returned. Rear wheel speed stayed zero. The driver
pressed the accelerator about 1.9 and 3.9 s after the last respective pulse.
These are changes in the request, not measured hydraulic pressure.

At all three pulses the vision lead was present and estimated to be moving
away (1.57, 2.21 and 3.95 m/s). The successful departure began with a lower
estimated lead speed, 1.24 m/s, but a sustained release. The presence of a
moving lead therefore did not distinguish a sustained release from a pulse.
These were openpilot vision estimates, not independent Nissan radar readings.

For the later stock hold, time zero as below, the planner cleared `shouldStop`
at +1.906 s (lead at 3.82 m) and set it again at +5.807 s (lead at 8.19 m).
It still estimated the lead moving away at 1.61 m/s when it asked to stop
again. The Leaf remained stationary. This longer release cannot be filtered
as a one-update pulse; stock ICC state is needed independently of the plan.

See the [offline release filter](../openpilot/zoompilot/README.md#standstill-release-filter)
for the replay and its limits.

#### Which stop request persisted?

The driving model kept asking to wait even as its lead estimate moved away.
In the last 20 stationary, pedal-free plans before each of the first two
accelerator presses (about one second), all 40 chose `e2e` for acceleration.
The lead-following controller (MPC) requested acceleration throughout.

| Median over those 20 plans | First departure | Second departure |
|---|---:|---:|
| Model acceleration before smoothing, m/s² | 0.001 | 0.032 |
| MPC acceleration candidate, m/s² | 0.554 | 0.861 |
| Model speed prediction 1 s ahead, m/s | 0.070 | 0.134 |
| Model speed prediction 3 s ahead, m/s | 1.366 | 2.372 |

At zoompilot `c165e8f3c`, `modeld_v2` computes `action.shouldStop` **before**
smoothing acceleration. It asks to stop below 0.3 m/s if the immediate
acceleration is below 0.1 m/s². At the successful release the model's
unsmoothed value was 0.114 m/s², while the logged smoothed value was only
0.084 m/s². Comparing the latter to the threshold would give the wrong answer.
The forecast was for motion later, not necessarily on the current update.
The logs cannot establish why the model kept postponing departure.

Cross-check (`stop_source.py`, local logs): matched 2,680 plans to model
messages by `modelMonoTime`. In the four stationary, pedal-free windows,
the model trajectory at 0.525 s and inversion of the 0.3 s smoothing filter
agreed within 0.00001 m/s² on all 1,300 samples. The trajectory reproduced
every model stop flag. Reconstructing the MPC candidate from the plan's
speeds and accelerations, combining the two stop flags with OR, then applying
the existing two-update release filter reproduced all 1,300 published stop
flags. The third (cruise) stop input is not separately logged. No extra veto
was needed to explain the result; this does not show it was always clear.

At the first stop the model cleared its stop flag for runs of two, one and
two updates. At the second it cleared it once for two updates. The pedal-free
departure had 23 consecutive clear updates before wheel motion. Waiting
for three clear updates suppresses the short pulses, but does **not** get
the car moving at the first two stops.

#### Same footage, stock model

The route named Firehose (August 31, 2025). Compared those recorded outputs
with the stock `driving_supercombo.onnx` pinned by zoompilot `c165e8f3c`,
running locally on CPU. Matched 3,599 pairs of full-resolution road frames
by camera frame ID and checked the narrow camera end timestamp against
`modelV2`. All 2,680 plan timestamps matched the corresponding model records.
Replayed both cameras continuously using the recorded calibration and delays,
with zero initial recurrent state and no lane-change pulses. The first stop
was about 49 s into replay. The HEVC recordings are compressed, not the live
camera buffers, and this was not a closed-loop comparison.

| Stationary, pedal-free window | Samples | Firehose stop flag clear | Stock stop flag clear |
|---|---:|---:|---:|
| Before first accelerator press | 254 | 5 (runs of 2, 1, 2) | 0 |
| Before second accelerator press | 653 | 2 | 0 |
| Pedal-free departure | 174 | 23 | 19 |
| Final stop including Nissan hold | 219 | 80 | 42 |

These use the same plan-aligned windows as above. Stock first cleared 0.20 s
later on the pedal-free departure and 1.20 s later during the final hold.
Neither model sustained a release on the first two stops. A clear model flag
alone is not a command to move. The local `stop-comparison.mp4` shows the
flags on the camera timeline; footage and model files stay outside the repo.

### Malfunction sequence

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
| +7.870 s | Status briefly returns from 40 to 8 while `longActive` remains true |
| +7.940 s | ICC off (status 0); `longActive` clears about 7 ms later |

So the car side keeps its own record of whether ICC is in control, and a
request that goes active while it is not is treated as a fault within one
frame. A hold that was already active when the car left ICC control drew no
reaction for 1.9 s. Substituting with ICC off is therefore not a way to drive
the car without ICC.

**Offline controller replay.** Replayed the recorded CAN and `carControl`
inputs through both zoompilot interfaces, with valid CAN on all 1,100 control
ticks. Both requested hold pressure 659 for the 200 ticks before status 24.
In the following 900 ticks the previous controller produced 794 active
`0x2B0` commands and one inactive command paired with nonzero pressure.
The [local status guard](../openpilot/zoompilot/README.md#icc-hold-guard)
produced 900 idle, zero-pressure pairs. This checks the controller with fixed
inputs, not the response of the rest of openpilot or the car.

## Fifth drive: ICC's low-speed cutoff

With the guard and the corrected hand-back (`gwrec8.log`): 102 s engaged,
45 s of substitution, no gaps, no warning. ICC cancelled itself three times
at 23.0 km/h (22.99, 23.01, 23.08) while openpilot was slowing for stop signs
with nothing ahead. The third drive's first release was at 23.18 km/h. On
the fourth drive the car passed through that speed to a stop three times
with ICC engaged, apparently with a vehicle ahead. That is stock ICC's own
limit without a lead; openpilot follows ICC's engagement, so it ends there.

## Parked check: manual brake and alpha longitudinal switch-off

With alpha longitudinal off, the driver saw the lamps light on all three
pedal presses. In `gwrec-parked-lamps-4835.log` the pedal (`0x239` byte 4
bit 5) and lamp (`0x35D` byte 4 bit 4) changed within one sample (60 ms)
of each other on all six edges. The pedal was down for 3.18, 3.17 and
3.00 s. From recorder time 4894 to 4912 s speed, wire friction pressure
and counter gaps were all zero. This checks the manual path only. Nobody
observed the physical lamps during the gateway braking above. See the
[relay paths](adas-silence-notes.md#stop-lamp-wiring).

Before the presses the recorder counted two counter discontinuities each at
4883.35, 4884.40 and 4891.09 s. It reported `selfdriveInitializing` at
4886.56 s. Its gap count combines `0x2B0` and `0x1C3`; it neither identifies
which frames were missed nor distinguishes a logging gap from a bus gap.

From 4883.41 through 4891.03 s all 136 samples showed heartbeat 1 (mirror
off), yet the recorder counted 385 `0x2F9` frames on bus 2 and none from
source 130. At 4891.09 s source 130 took over. The recorder's `nGwMir`
label assumes the two V-CAN segments are separate. A closed harness bypass
could also put the car's copy on bus 2. Check relay state and raw CAN
timestamps across reinitialization before attributing those frames to the
gateway or the gaps to forwarding.

**Full-rate replay of the parked transition.** The route changed during
switch-off. The last CAN batch of the old route and first of the new one
are 1.096 s apart. The summary recorder continued across that interval, so
the route files cannot recover the first pair of gaps. Do not count the
route boundary itself as a measured loss on the wire.

- Before the boundary (last 95 pairs checked), `0x2F9` differed on buses 0
  and 2; source 128 matched bus 2 in all 95. In the new route's first 6.7 s,
  all 335 pairs matched on buses 0 and 2 in the same batch, with neither
  128 nor 130. This supports a common segment during initialization.
- The first two CAN batches of the new route show counter steps 6→8 and
  2→0 for `0x2B0` and `0x1C3`. The panda's bus-1 core reset count changed
  from 10 to 11 across the route boundary.
- At +6.712 s the counters step 4→6 and 0→2. Source 130 appears at +6.722 s.
  The surrounding panda reports change from `elm327` to `nissan` and bus-1
  total errors from 10 to 11. Reported RX losses and buffer overflows stayed
  zero. The last two gap pairs coincide with panda initialization, but the
  logs cannot distinguish a missed observation from a forwarding interruption.

### Parked ProPILOT main-button check

In Park with alpha longitudinal off, the main button (`0x239` byte 3 bit 0)
was tapped twice. Cruise availability (`0x239` byte 2 bit 1) rose 40 ms
after the first press and fell 29 ms after the second, 11.36 s available.
`carState` followed both edges, with cruise enabled false throughout.
No SET or RES press was recorded. In the 23 s window around the taps:

- All 229 `0x30F` status bytes were zero. The `0x28F` control flag stayed
  clear, heartbeat stayed 1 and panda reported no faults.
- All 2,296 `0x2B0` requests were inactive and all 2,296 `0x1C3` requests
  had zero pressure. No counter gaps. All 1,150 `0x2F9` payloads on source
  130 matched bus 0 in order.

This distinguishes standby from engagement on the installed build. The
local hold guard was not installed. The route segment was copied while
recording; the incomplete final event was over 26 s after availability fell.

### Candidate on the parked comma, subscriber only

Ran the patched Nissan interface, release filter and ICC reporting helper in
a temporary process on the comma with the car in Park. The running stack and
`CarParams` had longitudinal off. The test subscribed to live CAN and checked
the running stack's `sendcan` separately. The candidate used the observed
fingerprint and a private in-memory configuration. Its returned frames were
inspected in memory only; the process had no publisher.

After one second of parser warm-up, 701 updates had valid CAN, `ICC OFF` /
`OP OFF`, idle propulsion and zero pressure in the candidate. ICC sample age
was 0.2–100.3 ms. There were 350 inline heartbeats, 351 request copies each
on sources 0 and 130, and no chassis counter gaps. None of 801 live `sendcan`
batches contained a longitudinal request. This did not exercise active
control, the screen renderer or a stop-to-restart transition.

### Recording the next parked transition

`tools/gw_trace.py` is a read-only companion to the summary recorder. With
openpilot's Python environment on the comma, start it while parked, before
the transition. Use a fresh output file. It exits after the requested time.

```sh
python3 gw_trace.py --live --seconds 120 > parked.jsonl
```

For offline replay use a full rlog, not a sampled qlog. Supply consecutive
segments from one route in order, in the `.#openpilot` shell:

```sh
python3 tools/gw_trace.py --cereal "$CEREAL" --opendbc-car "$CAR" rlog.zst > replay.jsonl
```

Compare services by `t_ns` (cereal event time, not individual wire arrival
time). Compare the raw `can` status to `carState.cruise_enabled` and
`carControl.long_active` separately. `carControl` includes cancel and resume
intent; `sendcan` records the queued bus-2 button and longitudinal frames,
not proof of delivery. Only `can` advances the counter checks.

`stock_restart` is a read-only annotation on `can` rows. It marks the two
observed paths 24 → 12 → 8 and 24 → 28 → 12 → 8, with an accelerator edge
at rest in hold and then both rear wheels moving with `0x28F` control set
within 2 s of that edge. Samples expire after 200 ms. Brake or cruise-button
input breaks the sequence. It does not authorize openpilot engagement.
Across the six stock segments with status 24, four matched (0.70–1.52 s
to both wheels moving). Three still had accelerator input at that point.
The brake exit and the segment ending in hold did not match. Neither did
the fourth drive's pedal-free restart while status stayed at 8, or its
later warning sequence. For rearm tests see the [zoompilot guard](../openpilot/zoompilot/README.md#icc-hold-guard).

`batch_dt_ns` measures spacing between CAN batches, including those
with no selected frames. Each valid-length `2B0` and `1C3` after the first
has its own `dt_ns` and `gap`. A full counter wrap can hide lost frames.
Check `valid`, panda uptime, buffer overflows, CAN loss/error/reset counts
and initialization events around each discontinuity. A long batch interval
on its own cannot locate the loss. Confirm suspected forwarding loss with
independent captures on both sides of the gateway.

`2F9` sources 0, 2, 128 and 130 are recorded separately. Source 2 identifies the
segment, not the sender. Panda `harnessStatus` reports connection/orientation,
not relay contact position. Use independent contact observation to establish
bypass. For physical lamp measurements see the [rev B bench matrix](rev-b-stop-lamps.md).

## Sixth drive: the installed setup again

Board firmware `0b1246c`, the request-copy panda change, none of the
candidate patches (`gwrec9.log`, 20 Hz). 183 s engaged over six engagements,
57 s of substitution, no counter gaps, never two request copies, no warning.
The guard against commanding over an inactive ICC had nothing to block.

- Once stock ICC braked hard by itself (its own brake marker, pressure to
  486, more than openpilot asked), apparently for a vehicle ahead, down to
  1.5 km/h. The lamp bit was on for that.
- Once openpilot alone brought the car to rest with light friction (pressure
  to 46). The lamp bit stayed off. Across the drive it was on in 59 of the
  61 moving friction samples where stock was on its marker, and in 10 of the
  52 where it was not (the half second after stock lets go).
- ICC cancelled itself at 23.1 km/h again while openpilot was slowing with
  nothing ahead, which the driver experienced as not stopping for stop signs.
- After the stop the car did not move off by itself; the driver used the
  accelerator after 0.6 s, so this run does not show whether it would have.

Vehicle speed reaches the ADAS unit over V-CAN only, through the comma's
panda: `0x280`, `0x284`, `0x285`, `0x286`, `0x354` and `0x355` on the car side
all follow it (correlation above 0.995), and none of the Chassis CAN frames
do. `0x27A` from the ADAS side follows it too (0.9998), which may be the ADAS
unit's own figure. Both of ICC's limits here, the cutoff and the standstill
hold, depend on that speed. Nothing has been tried with it.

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
