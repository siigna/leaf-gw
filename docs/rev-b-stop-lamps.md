# Rev B stop lamps: bench acceptance criteria

Proposed requirements, not a released board design. Rev A has no dedicated
lamp output. Treat gateway braking as unlit: the [fourth drive](rev-a-first-run.md)
had no indication in 838 moving friction frames. The parked check verified
manual braking only. See [stock holds and relay paths](adas-silence-notes.md#moving-braking-and-stationary-hold-in-the-stock-logs).

## Electrical review

The 2018 NAM diagrams (printed pp. 84, 130–133) show independent **commands**
but shared power and output wiring. E55 and E71 take contact power from the
same fused feed as the pedal path. Both relay outputs and the stop-lamp switch
output meet at E51. The pedal position switch is a separate circuit. A high
voltage at the junction can appear on the load side of an open contact, too.
It cannot identify the source or prove that any individual lamp works.

For relay attribution, record independent coil observations **and** contact
branch current. A coil command alone does not establish conduction. Record
the pedal path separately. Check the reference fixture with each path alone
before interpreting overlap; current can divide unequally between contacts.
Check the shared feed as a common failure point, not as three independent
supplies. Compare factory control signals for unintended coupling, rather
than treating voltage on a shared output as backfeed.

The [rev A netlist](../hardware/board/out/leaf_gw.net) confirms:

- K1 and K2 share `+5V_IGN` and `RELAY_COIL_LO`. Their driver and sense
  circuit belong to CAN bypass and termination. Neither is an independent
  output for lighting.
- The 18-way connectors expose no lamp circuit. Positions 10 and 12 are
  12 V pass-through nets, not spare signal pins. Box-side 9 and 11 must stay
  open. Spare MCU pins have no external connection or automotive interface.
- Direct lamp hardware therefore needs an additional interface and a mating
  harness design. Preserve the [no-cut requirement](../hardware/board/SPEC.md#requirements)
  and stock operation with the additional interface unplugged or unpowered.
  No electrical compatibility with a parallel driver has been established.

## What to measure

Use an isolated bench fixture. Record the factory lamp requests, independent
observations of the E55 and E71 relay states, the pedal switch, lamp supply
voltage and actual light at left, right and centre. Record gateway power,
reset, bypass and output state on the same timebase. Verify clock alignment
with a common observed transition. A commanded output, energized coil or CAN
status alone is not proof of light. A simulated load can establish electrical
behaviour but cannot pass the optical checks.

Start with the unmodified fixture as a reference. Repeat each case with the
board installed and unpowered, booting, in bypass and online as applicable.
Record both edges and the longest dark or unintended lit interval for each
lamp. Keep the reference captures, board revision and firmware ID with the
results. No vehicle actuation is needed for this matrix.

## Offline optical check

`tools/lamp_check.py` reads synchronized digital samples from a fixture, not
the comma recorder. Supply a CSV with this exact header:

```csv
t_ms,expected,pedal,e55,e71,can_lamp,left,right,centre
```

Use strictly increasing integer milliseconds and binary channels. `expected`
is the independent test sequence, not a value derived from pressure, feedback
or CAN. `pedal`, `e55` and `e71` indicate measured conducting paths; `can_lamp`
is the status bit. The final three columns are independently calibrated optical
observations. Keep raw current, voltage and optical captures for review. Do
not fill missing channels with zero or interpolate through gaps.

```sh
python3 tools/lamp_check.py capture.csv --max-gap-ms "$GAP" \
  --onset-ms "$ONSET" --release-ms "$RELEASE"
```

Set all three limits from the fixture test plan. Start and end with idle
samples and include at least one complete demand. Exit 2 means invalid input,
1 means an optical failure and 0 means the captured optical transitions met
the supplied limits. Any observed dropout after onset or flash after release
fails, including during hand-off. A short demand missed entirely also fails.
The longest mismatch spans measure first to last mismatched sample, including
edge delays; a single bad sample spans zero milliseconds. Sampling cannot
exclude shorter events between observations. Source counts and CAN mismatches
are diagnostic only. A passing trace does not establish full matrix coverage.

## Acceptance matrix

| Case | Required observation |
|---|---|
| Idle, power-up, reset, shutdown | No extra flash or persistent illumination. |
| Pedal, E55 and E71 separately, then overlapping | Each factory path still lights all three lamps. Releasing one source cannot extinguish another. No backfeed into inactive paths. |
| Added friction with no factory lamp demand | All three lamps illuminate. Verify against the physical load even if CAN status looks correct. |
| Moving brake to stationary hold | No dark interval while lamp demand continues, including when requested pressure reaches zero. |
| Hold to factory control, pedal takeover, release in either order | No flicker during overlap, no early extinction and no stuck indication after final release. |
| Loss of command, watchdog, brownout or bypass during braking | Factory paths remain independent. No added braking may continue without verified illumination. Check the transition as well as the final state. |
| Open load, stuck output, lost or stuck feedback | Distinguish missing light from unintended light. Detect the fault, inhibit added braking and preserve factory operation. Demonstrate recovery separately. |

Exercise faults on a protected fixture, including faults present at startup.
A test must detect a disconnected lamp even if the other two and the CAN
indication are normal. Verify no new factory diagnostic faults. The existing
CAN bypass and termination driver must remain independent of lamp control.

## Decisions still needed before sign-off

- Establish which relay operates in moving braking and hold on the relevant
  vehicle variant. Confirm output loading, isolation and diagnostic behaviour.
- Define the production feedback coverage, fault response and recovery rules.
  Bench instrumentation is not onboard monitoring.
- Set quantitative onset, release, diagnostic and hand-back limits against
  the applicable lighting requirements and measured factory behaviour. The
  observed 175 ms median is a CAN timing measurement, not an acceptance limit.
- Specify regen-only behaviour independently. No pedal and no ICC request
  does not identify e-Pedal or establish that lamps should be off.
