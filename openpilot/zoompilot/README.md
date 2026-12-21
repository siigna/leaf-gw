# zoompilot port of the Leaf longitudinal patches

zoompilot is sunnypilot with Jetlink; its opendbc is a fork of sunnypilot's on
the newer safety layout (`safety_setup` / `safety` structs, `exit_controls()`).
This patch is the [`../sunnypilot`](../sunnypilot) set rebased onto
**zoompilot/opendbc `01d91543`**, the commit zoompilot/openpilot `develop`
(`2169d9bd2`, 2026-12-20) pins. Same frames, limits, heartbeat gate, `INLINE`
readiness gates and follow check.

Check it: `nix develop .#openpilot --command openpilot/check-forks.sh zoompilot`.

## ICC hold guard

The local patch requires a fresh `0x30F` on bus 2 (age under 200 ms at
10 Hz) with **all of byte 0 equal to 8** for active longitudinal output.
The usual cruise-enabled bit also stays set in states 24 and 40. If an
active request loses that qualification, the controller sends idle `0x2B0`
and zero-pressure `0x1C3` and reports zero applied acceleration. Hold clears
`cruiseState.enabled` for openpilot longitudinal without raising `accFaulted`.
There is no automatic resume. A brief return to 8 alone cannot restart the hold.

**Driver rearm (offline candidate).** After the block, both openpilot enable
flags must be off. With stock status 0, the interface must see the physical
bus-0 buttons released and then a new SET or RES press. Status 8 must follow
the press and persist across distinct samples at least 100 ms apart, within
500 ms of the press. Pedal input, cancel, ambiguous buttons, invalid CAN,
missing cruise availability or stale inputs invalidate the attempt. The
controller stays idle during qualification. Only the normal `pcmEnable`
path may then engage openpilot. No generated button press is involved.
These are candidate timing windows, not Nissan specifications.

Tested on the host, including [fourth-drive replay](../../docs/rev-a-first-run.md#fourth-drive-openpilot-stops-the-car).
This guard is not installed on the comma. Synchronous replay through zoompilot
`c165e8f3c`'s `CarEvents` and `StateMachine` produced `pcmDisable` on the first
tick after status 24. With the recorded actuator targets and controlsd's
cruise flag logic there was no SET, RES or cancel in the following 900 ticks,
including the brief return to 8. This did not exercise process timing, MADS,
driver alerts or vehicle response.

**Engagement versus actual ICC status.** In four
stock recordings, after 24 the car passed through 12 (twice preceded by 28)
and returned to 8 without clearing the cruise bit. Accelerator input preceded
all four exits; none recorded RES. With an inline heartbeat supplied offline
and openpilot inactive, the patched interface still reported cruise disabled
as wheel speed rose in all four. A disabled indication here does not mean
Nissan stopped controlling. Simply restoring `cruiseState.enabled` would
create a `pcmEnable` edge. These restarts do not qualify as driver rearm.

For a separate replay, pre-set the block before 36 stock 0 → 8 transitions
and supplied inline heartbeats in memory. Five reached `pcmEnable`; 30 had
pedal input and one dropped back out after about 30 ms. With the SET/RES
presses removed from those inputs, none cleared the block. These were
ordinary stock engagements, not 36 recorded restarts from hold. The replay
does not establish how a driver would see or manage a rejected handoff.

## Standstill release filter

[`planner/leaf-hold-release.patch`](planner/leaf-hold-release.patch) is an
offline candidate for zoompilot **openpilot** `c165e8f3c`. The existing
`StopHold` releases on the second consecutive clear planner update. For an
already held Leaf or Leaf IC with valid CAN, longitudinal active, cruise
enabled, standstill and neither pedal pressed, the candidate waits for a
third. A stop request still takes effect immediately. It never initiates a
restart, sends a RES button or overrides the ICC guard.

In the [fourth drive](../../docs/rev-a-first-run.md#why-the-first-two-stops-did-not-restart-unaided),
all three short releases followed exactly two clear model updates. Matched
2,680 plans to model messages by `modelMonoTime`. The raw combined stop
decision before filtering is not logged; replay used the model bit to
reconstruct the four release edges while ICC was controlling and retained
the published plan elsewhere. A [separate reconstruction](../../docs/rev-a-first-run.md#which-stop-request-persisted)
using both the model and the recorded MPC trajectory confirmed all four
edges. Neither replay reran perception or solved the MPC again. The extra
update suppresses brief releases but cannot make a persistent stop request clear.

Paired `LongControl` and Leaf controller runs over 12,800 control ticks with
the same recorded CAN and acceleration targets removed the three brief drops
in requested pressure and delayed the sustained release by 49 ms. Both runs
kept output idle after ICC took over hold. Fixed inputs cannot predict the
resulting motion. The patch is not installed. Its tests are in
`openpilot/sunnypilot/selfdrive/controls/lib/tests/test_leaf_release.py` in
the patched tree.

## Separate ICC and openpilot reporting

[`ui/leaf-icc-report.patch`](ui/leaf-icc-report.patch) targets the zoompilot
**openpilot** tree at `c165e8f3c`, alongside this directory's **opendbc**
patch. It is separate because `check-forks.sh` applies the top-level patch
to opendbc only. Neither the local guard nor this display is deployed.

`card` publishes `carStateSP.zoompilot.leafIcc` from the parser's stock byte,
sample timestamp and guard latch. This is display and logging data only.
The comma four's sunnypilot UI shows two labels around the distance bars
when that indicator is visible. Other cars and older logs have no report.

| Label | Meaning |
|---|---|
| `ICC ON` | Nissan reported 8 across distinct samples spanning at least 100 ms. |
| `ICC HOLD` | Nissan reported 24. This is not a pressure measurement. |
| `ICC OFF` | Nissan reported 0, including standby. |
| `OP REQ` | `carControl.longActive` is true and the guard is clear. This does not prove the gateway selected the request. |
| `OP BLK` | The longitudinal guard is latched. Nissan can still be active. |
| `OP OFF` | No active longitudinal request and the guard is clear. |
| `?` | Unclassified, invalid or stale data. A stale ICC sample (200 ms) makes both labels unknown. |

Host check with the two patched roots on `PYTHONPATH`, inside the
`.#openpilot` shell:

```sh
PYTHONPATH="$DBC:$OP" python3 -m pytest -q --noconftest -c /dev/null \
  "$OP/openpilot/sunnypilot/selfdrive/car/tests/test_leaf_icc.py"
```

Replay through the patched interface, reporting hook and serialized messages
gave `ICC ON` / `OP BLK` during movement in all four stock restarts. The
warning sequence showed no return to `ICC ON` after hold. The renderer was
checked with simulated drawing calls, not on the device.

## An installable build

The previously published build predates the local guard and the request-copy
block. Do not enable longitudinal with that build on mirroring firmware.
Historical installation references:

- `github.com/siigna/opendbc`, branch `leaf-gw` (`a787bf15`): this patch on
  `01d91543`.
- `github.com/siigna/openpilot`, branch `leaf-gw` (`8fc20317a`): zoompilot
  `develop` `2169d9bd2` with the opendbc submodule pointed there, nothing else.

On the comma's setup screen, custom software URL:
`installer.comma.ai/siigna/leaf-gw`. It is a source branch, so the device
builds it on first boot, panda firmware included.

**Bench / test car only.** Not shown yet: that the branch builds on a comma
four, and substitution on a car (`docs/rev-a-first-run.md`). The MISRA checks
were not run on the patch (no cppcheck in the dev shell; they fail the same
way on the untouched tree).
