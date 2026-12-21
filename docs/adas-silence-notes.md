# Notes from the ADAS-silence approach (djh20)

djh20 has openpilot longitudinal working on a 2019 Leaf (New Zealand,
sunnypilot) by the other route: silence the ADAS control unit and send its
frames from the comma. He posted what he found on Discord between 2026-12-18
and 2026-12-20. These are his observations, on his car; nothing here was
checked on ours, and his code isn't public yet. They matter to leaf-gw because
the same car modules receive our frames.

## What he does

- Silences the ADAS control unit by holding it in a KWP programming session:
  diagnostic address `0x75D` (replies on `0x77D`), start with `10 85`, kept
  alive. Communication-control requests didn't work for him.
- Sends the ADAS unit's frames himself, including `0x2B0` (propulsion) and
  `0x1C3` (friction brake). The car accelerates, brakes to a stop at a red
  light and resumes without input.
- Silencing the front camera (StarPilot's approach) does not stop `0x2B0` /
  `0x1C3`: they come from the ADAS unit. That agrees with
  [`esm-findings.md`](esm-findings.md).
- Leaving out the camera-related frames (`0x2CA`, `0x2CB`, `0x2CC`, `0x2EC`,
  `0x2EE`) keeps longitudinal working but sets DTCs.
- He loses AEB, and openpilot has to read the cruise buttons and keep its own
  set speed, because the ADAS unit no longer does.

## What it means for leaf-gw

**The car acts on substituted `0x2B0` / `0x1C3`.** Until now we had only shown
that we decode the stock frames correctly (blocker #1). His car accepting
replaced values, down to a stop and a restart, is the first evidence for the
other half.

**An acceleration request can fault the VCM.** He got `P1568-86` (EV/HEV, an
ICC fault), after which the car ignored propulsion requests until restarted. It
stopped once his requests were capped by a speed-dependent maximum taken from
stock ACC logs. Our `ACCEL_BP` / `T_BP` curve (`openpilot/leaf_gw_long.py`) is
the fleet median and has no speed-dependent cap.

The same 107 segments (250,004 active `0x2B0` samples from 27 cars; lower T is
more acceleration) give the strongest stock request by speed:

| speed, m/s | samples | cars | lowest T | 0.1 % | 1 % |
|---|---:|---:|---:|---:|---:|
| 0–1 | 2,405 | 6 | 2218 | 2220 | 2258 |
| 1–2 | 1,992 | 6 | 2511 | 2513 | 2591 |
| 2–4 | 3,805 | 7 | 2421 | 2423 | 2436 |
| 4–6 | 1,801 | 6 | 2515 | 2517 | 2539 |
| 6–8 | 3,167 | 7 | 2228 | 2229 | 2254 |
| 8–10 | 6,720 | 9 | 2206 | 2207 | 2214 |
| 10–13 | 18,228 | 12 | 2230 | 2252 | 2317 |
| 13–16 | 15,663 | 12 | 2219 | 2229 | 2273 |
| 16–20 | 48,211 | 19 | 2261 | 2265 | 2291 |
| 20–25 | 53,296 | 15 | 2247 | 2248 | 2264 |
| 25–30 | 63,353 | 13 | 2198 | 2199 | 2258 |
| 30–40 | 31,363 | 8 | 2215 | 2220 | 2359 |

From 6 m/s up, stock goes to about T 2200–2260 at every speed, and from a
standstill to 2218. openpilot's limit is T 2272 (`T_MAX_ACCEL`, also panda's
`min_gas`), which 0.8 % of the stock samples exceed, so above 6 m/s we never
ask for more than stock does and this sample shows no speed dependence to cap
by. Between 1 and 6 m/s the sample is thin (six or seven cars, a few seconds
each) and stock was never seen below T 2421 there. That was too little data:
on our own car, with the gateway forwarding, stock asked for T 2138 at
11–22 km/h and T 2350 below 10 km/h ([`rev-a-first-run.md`](rev-a-first-run.md)).
So stock shows no low-speed cap, and no cap was added. What tripped djh20's
fault is still unknown; ask him for the T and speed at which it fired.

**Brake lamps.** His car's brake lamps stay dark while openpilot brakes. The
ADAS unit normally lights them, and his is silent. Ours keeps running, but it
doesn't know openpilot is braking: when openpilot's request wins the
arbitration, the ADAS unit itself is asking for nothing. So leaf-gw has the
same problem until shown otherwise. The service manual (ProPILOT system
description, ADAS control unit outputs) lists three ways the ADAS unit reaches
the lamps:

| to | over | signal |
|---|---|---|
| chassis control module | CAN | ICC brake hold drive signal: "activates brake hold and turns ON the stop lamp" |
| BCM | CAN | stop lamp ON request signal |
| brake hold relay | a wire (ADAS unit terminal) | brake hold relay drive signal, about 12 V idle, 0 V to operate |

### What the fleet logs show (2026-12-20)

From 107 stock segments of 31 cars in comma's public `commaCarSegments`
(Nissan A harness), sampling every frame's latest payload at each `0x1C3`:

- **Stop lamp status: `0x35D` byte 4 bit 4** (V-CAN). It is set in 98.8 % of
  samples with the brake pedal pressed, in 94.5 % of samples where the ADAS
  unit asks for friction braking with no pedal, and in 0.4 % of ICC cruising
  without a friction request. (14 % with ICC off and no pedal: lamps lit by
  something else, such as e-Pedal deceleration.)
- **The bit the lamp follows: `0x1C3` byte 5 bit 2** (mask `0x04`), on Chassis
  CAN 2, ADAS unit to CCM. With no pedal, the lamp bit turns on 70 ms after it
  rises and off 70 ms after it falls (p10 70, p90 80 ms, 21 edges each way).
  The ADAS unit raises it about 110 ms after the friction request starts and
  holds it about 0.5 s after the request ends; in those 0.5 s the lamp stays
  on with the request already gone (5,115 samples), and a request without the
  bit has the lamp off (137 samples).
- Three other bits come on with ICC friction braking but the lamp does not
  follow them: `0x1C3` byte 5 bit 7 (the request's own active flag), `0x28E`
  byte 2 bit 0 and `0x2AA` byte 2 bit 5. The lamp trails their rise by
  130–180 ms and their fall by about 0.55 s.
- Stock ICC does not light the lamps for regen-only slowing: no friction
  request, no lamp.

`0x1C3` byte 5 bit 2 is what `leaf_1c3_encode()` calls `brake_mode`, and the
gateway already sets it whenever it substitutes a friction request
(`gw_engine.c`: `leaf_1c3_encode(out, chosen, chosen > 0, chosen > 0, ...)`).
The [fourth drive](rev-a-first-run.md) found no lamp indication in 152
moving friction samples. Setting that bit alone did not reproduce stock
behaviour. The parked pedal check confirmed the indication for manual
braking only. Treat gateway braking as unlit and unsuitable for road use.

### Moving braking and stationary hold in the stock logs

Rechecked all 107 segments (31 device IDs) at each `0x1C3`, using the latest
pedal, rear wheel speed, lamp and `0x2B0` signals no older than 100 ms. That
left 625,551 samples. The rows below exclude pedal presses. Counts are CAN
samples, not independent stops or observations of the physical lights.

| Condition | Lamp status on | Segments |
|---|---:|---:|
| Above 1 km/h, `0x2B0` active, positive pressure request, `0x30F` byte 0 = 8 | 5,477 / 5,836 | 11 |
| Same, after 1 s continuous | 397 / 397 | 5 |
| After 1 s continuous, without requiring a fresh `0x30F` or a particular status value | 3,996 / 3,996 | 9 |
| Stopped, `0x2B0` inactive, status 24, positive pressure request | 70 / 70 | 3 |
| Stopped, `0x2B0` inactive, status 24, zero pressure request | 4,202 / 4,202 | 6 |
| Above 1 km/h, `0x2B0` inactive, status 0, zero pressure request and brake mode clear, after 1 s continuous | 9,908 / 73,877 | 67 |

Status, where required, also expires after 100 ms. Continuous windows restart
on a missing condition, a gap over 30 ms or a segment boundary. The last row
cannot be attributed to e-Pedal without an independent indication of its state.

In 22 moving, active, pedal-free runs starting with a rise from zero requested
pressure and the lamp initially off, the first lamp indication followed the
rise by 70–191 ms (median 175 ms; no `0x30F` filter). This measures from the
pressure request, not the later brake-mode edge discussed above.

In three pedal-free stops status changed from 8 to 24 about 3.03–3.04 s
after rear wheel speed reached zero. Requested pressure reached zero another
240–250 ms later. Brake mode and lamp status stayed set. Zero **requested**
pressure does not establish release of the physical brakes. A lamp design
based only on positive pressure would miss the hold; these data do not say
which relay carried it.

Local analysis: `lamp_windows.py` extracts the signals; `lamp_report.py`
summarizes the resulting `lamp_windows.npz`.

### Stop-lamp wiring

The 2018 Leaf NAM wiring manual (January 2020, printed pp. 84, 132–133)
shows more on the driver assistance sheets than on the stop lamp sheet:

- The pedal switch E102, ICC brake hold relay E55 and ADA2 brake relay E71
  feed the same stop-lamp circuit at joint connector E51. They are separate
  paths; seeing the pedal light the lamps does not test either relay.
- ADAS connector M2 terminal 17 controls E55. The ADAS physical values table
  gives 10–16 V idle and approximately 0 V operated. The chassis control
  module controls E71 separately. The logs do not measure either coil.
- The [rev A connector](../hardware/board/SPEC.md#the-18-pin-connector)
  carries neither relay control. The board's coil driver is dedicated to
  CAN bypass and termination. Direct relay control would need new hardware
  and a harness connection. The diagram does not establish that a parallel
  driver is compatible with the factory output or its diagnostics.

Two smaller differences from stock either way: we set the bit at the same
moment as the request and drop it with the request, where stock is 110 ms
later on and 0.5 s later off; and openpilot's regen-only slowing shows no
lamps, as in stock ICC.

Method: scratch scripts (not in the repo) that count, per bit of every id, how
often it is set with the pedal pressed, with an ICC friction request and no
pedal, in ICC cruise, and with ICC off; then edge timing against the lamp bit
for the candidates, skipping episodes with the pedal within 0.5 s before or
1 s after.

He also found that an active test on the ADAS unit can light the lamps, but
not while it is in the programming session; that route doesn't apply to us.

**Hold and resume.** His car resumes behind a lead without button presses
because it never enters stock ACC's hold state. Ours keeps the stock ADAS unit
in charge of hold, so `autoResumeSng` stays off (`openpilot/README.md`).
