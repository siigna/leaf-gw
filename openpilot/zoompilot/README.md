# zoompilot port of the Leaf longitudinal patches

zoompilot is sunnypilot with Jetlink; its opendbc is a fork of sunnypilot's on
the newer safety layout (`safety_setup` / `safety` structs, `exit_controls()`).
This patch is the [`../sunnypilot`](../sunnypilot) set rebased onto
**zoompilot/opendbc `01d91543`**, the commit zoompilot/openpilot `develop`
(`2169d9bd2`, 2026-12-20) pins. Same frames, limits, heartbeat gate, `INLINE`
readiness gates and follow check.

Check it: `nix develop .#openpilot --command openpilot/check-forks.sh zoompilot`.

## An installable build

The patched tree is also pushed, so a comma can install it:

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
