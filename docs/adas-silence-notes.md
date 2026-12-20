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
the fleet median and has no speed-dependent cap. To do: take the highest stock
request by speed from the 37-car logs and bound ours by it.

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

The first travels on the bus the gateway sits on (ADAS unit to CCM, Chassis
CAN 2), so the gateway could set it in a frame it forwards. The second reaches
the BCM through the 6CH gateway, on the bus the comma sits on. Neither frame
nor bit is identified yet. To do: in stock ACC logs, find the bits that follow
the stop lamp while the driver's foot is off the brake.

He also found that an active test on the ADAS unit can light the lamps, but
not while it is in the programming session; that route doesn't apply to us.

**Hold and resume.** His car resumes behind a lead without button presses
because it never enters stock ACC's hold state. Ours keeps the stock ADAS unit
in charge of hold, so `autoResumeSng` stays off (`openpilot/README.md`).
