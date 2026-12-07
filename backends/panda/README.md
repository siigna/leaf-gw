# panda / Ocelot backend

Runs the gateway core as comma-panda custom firmware, on two boards:

| board | scons project | board definition |
|---|---|---|
| **RetroPilot Ocelot Pro** (STM32F413, 3× TJA1042), the bench platform | `leaf_gw` | the tree's `boards/gateway.h` |
| **the leaf-gw board** ([`hardware/board/`](../../hardware/board/SPEC.md)) | `leaf_gw_board` | `board_leaf_gw.h`, built in as `boards/leaf_gw.h`, selected with `-DLEAF_GW_BOARD` |

Both are panda-compatible, so stock panda firmware + Cabana can do the phase-0
capture on the Ocelot before any custom code.

`gw_panda.c` is a bare-metal, **interrupt-driven interceptor** modeled on the
RetroPilot ocelot `smart_dsu` MITM reference. Unlike the FreeRTOS backends it
does **not** use a blocking HAL seam; it calls the pure, host-tested
core (`leaf_gw.c`, `gw_engine.c`) straight from the CAN RX interrupts — the way
panda-class firmware forwards frames. The relay, watchdog and fault handling
live in `gw_supervisor.c`, also pure and host-tested (`test_gw_supervisor.c`).

Bus map (Ocelot H1, and the board's transceivers 1–3): **CAN1 = Chassis CAN
ADAS side**, **CAN2 = Chassis CAN car side**, **CAN3 = V-CAN tap** (openpilot's
`0x2B0`/`0x1C3`, the gateway's `0x5FF` heartbeat).

> **UNTESTED ON HARDWARE, BENCH-ONLY.** Both images compile, link and sign for
> the F413 (below), but neither has run on a board, and nothing here has run on
> a Leaf. Validate the 0x2B0 / 0x1C3 layouts on a real ZE1 (tracker issue #5)
> and work through [`BRINGUP.md`](BRINGUP.md) on the bench first. Never on a
> car anyone drives.

## Building

`nix build .#ocelot-firmware` builds both images offline from the pinned
RetroPilot tree and leaves them in `result/`:

| file | what |
|---|---|
| `bootstub.bin` | the tree's bootstub, flashed at `0x08000000`; checks the signature, then jumps to the app |
| `leaf_gw.bin.signed` | Ocelot image, flashed at `0x08004000` |
| `leaf_gw_board.bin.signed` | leaf-gw board image, flashed at `0x08004000` |
| `*.elf` | the same with symbols, for SWD debugging |

Images are signed with the tree's debug key, which the bootstub from the same
build accepts (`ALLOW_DEBUG`). `nix flake check` runs the same build
(`checks.ocelot-firmware`), and also checks that only the board image contains
`board_leaf_gw`, so the build-time selection can't silently fall back to the
Ocelot's board.

By hand, inside the RetroPilot `ocelot/firmware/` tree (`nix develop .#panda`
gives `arm-none-eabi-gcc`, scons and pycryptodome):

1. `mkdir firmware/leaf_gw` and copy in `gw_panda.c` (as `main.c`) and the
   repo's `leaf_gw.{c,h}`, `gw_engine.{c,h}` and `gw_supervisor.{c,h}`.
2. Copy `board_leaf_gw.h` to `firmware/boards/leaf_gw.h`.
3. Copy the cut-down `smart_dsu/can.h` to `firmware/leaf_gw/can.h`. Every
   RetroPilot pedal-like core ships one; `gw_panda.c` includes it as `"can.h"`.
4. `python3 ocelot_register.py firmware/SConscript` adds both projects to the
   `projects` dict and links the three core objects into their `Program(...)`
   (panda builds a single main TU).
5. `cd firmware && PROJECT=leaf_gw scons -u` and/or
   `PROJECT=leaf_gw_board scons -u`. Both share `leaf_gw/main.o`, which scons
   rebuilds when the flags change, so build one project per invocation.

## What differs on the leaf-gw board

- **Clock.** The tree's `clock_init()` is written for the Ocelot's 16 MHz
  crystal; the board has 8 MHz (SPEC "MCU"). `leaf_gw_clock_init()` sets PLL
  N = 192 instead of 96, which gives the Ocelot's clocks (96 MHz SYSCLK, 24 MHz
  APB1 for CAN, 48 MHz USB). The bootstub still runs the tree's
  `clock_init()` (48 MHz on our crystal); that only matters for its USB soft
  flasher, which we don't use.
- **Ignition sense** on PA1 (ADC1_IN1), VIN_PROT through 100k / 22k. Below
  8 V (`SUP_IGN_MIN_MV`) the gateway won't engage, and drops out if engaged.
  Both are debounced (`SUP_IGN_DEBOUNCE_MS`, 20 ms, one ADC sample per pass):
  ignition counts as lost only after reading low continuously for 20 ms (in
  the pass that crosses it), and engaging needs 20 ms of it continuously above,
  so one noisy sample can't drop a bridge that can't release. On
  USB power alone VIN_PROT is 0 V, so the board stays in passthrough (and the
  relay coil has no supply there anyway).
- **Watchdog kick** on PC6 (TPS3828 WDI), **status LED** on PC7. The Ocelot
  build leaves both alone.
- **Two coil switches and coil sense.** PB12 (Q1, behind the watchdog AND
  gate) and PC8 (Q2) in series; PB0 (ADC1_IN8) reads the coils' low side
  through 22k / 10k. The Ocelot build has neither (`sup_init(.., false)`): it
  skips every coil check and its `sup_hw_coil_pulse` is a stub, but it still
  runs the bypass-opened probe. PA10, PB4 (bootloader pins with pull-ups) and
  PB13 are never configured.

## Relay, watchdog and faults

`gw_supervisor.c`, called once per main-loop pass:

| state | transceivers | relays (PB12 + PC8) | WDI (PC6) | probe | forwarding | heartbeat | LED |
|---|---|---|---|---|---|---|---|
| `WAIT` | on | off (stock) | floating (watchdog off) | off | off | status 0 | 1 Hz blink |
| `ENGAGING` | on | **on** | toggling | off | off | status 0 | on |
| `PROBING` | on | on | toggling | **armed** | off | status 0 | on |
| `ENGAGED` | on | on | toggling every 100 ms | off | **on**, substituting | `INLINE` (+ `OP_ACTIVE`) | on |
| `PASSTHRU` (stuck policy) | on | off (but held) | floating | off | **on**, unmodified | **none** | 5 Hz blink |
| `FAULT` (latched) | standby | off | floating | off | off | **none** | 5 Hz blink |

- `WAIT` → once the transceivers have been up 10 ms, ignition has read on
  for the last 20 ms, no
  controller is bus-off, and both Chassis CAN sides received a frame in the
  last 250 ms: the **coil self-test**, all in one pass, each step one pulse
  with interrupts off (`leaf_gw_coil_pulse`): set the switches, wait 0.4 ms
  (≥ 5 × the 69 µs sense RC), read PB0, switch both off again. A pulse lasts
  about 0.4 ms (cap `SUP_COIL_PULSE_MAX_US` 0.5 ms); the G6K datasheet gives
  only a 3 ms *maximum* operate time, no minimum, so "a pulse doesn't move the
  contacts" is a bench check (`BRINGUP.md` 5a).

  | step | expect | low means | fault bit |
  |---|---|---|---|
  | a. both off | high (> 1.0 V at PB0) | stuck (policy below) | `SUP_F_STUCK` |
  | b. Q2 only (PC8) | high | Q1 shorted | `SUP_F_Q1` |
  | c. Q1 only (PB12; WDI is armed first) | high | Q2 shorted | `SUP_F_Q2` |

  Any reading between 0.3 V and 1.0 V is `SUP_F_COIL`. It stops at the first
  wrong reading and never energizes; pass → `ENGAGING`.
- `ENGAGING`: both switches on (PC8, then PB12). From 2 ms on (≥ 1 ms on the
  1 ms tick) the sense must read low (< 0.3 V); high = `SUP_F_DROP`. After 10 ms
  (G6K operate ≤ 3 ms, plus bounce) → `PROBING`.
- `PROBING`, the **bypass-opened probe**. Coil sense alone can't see a welded
  NC contact (or a bypass that stays closed for any other reason), and
  forwarding over a closed bypass would put every frame on the car's bus
  twice. The probe transmits nothing: on one CAN bus each id has a single
  transmitter, and stock the two halves are one bus, so once split they carry
  disjoint ids, while joined every frame reaches both controllers. With
  forwarding off, the RX interrupts mark each id seen per side
  (`sup_probe_rx`, ids folded to 11 bits; a fold collision reads as joined,
  failing toward stock). An id seen on both sides = bypass closed:
  `SUP_F_BYPASS`, release. Pass = at least 4 frames on **each** side with no
  shared id → `ENGAGED`, forwarding on. Not decided within 50 ms (a quiet side)
  also counts as `SUP_F_BYPASS`. The split, unbridged window is therefore the
  10 ms settle plus the probe, typically one or two 10 ms frame periods.
- `ENGAGED`: only now do the RX interrupts forward (and substitute). The
  sense is read every pass: high = relays dropped, the NC bypass is back on the
  bus → `SUP_F_DROP` in that same pass; mid-range = `SUP_F_COIL`.
- Any fault in `ENGAGING` / `PROBING` / `ENGAGED` / `PASSTHRU` → `FAULT`, in
  this order in one pass: probe disarmed, forwarding off (and the queued
  chassis TX frames dropped), relays off (PB12, then PC8), WDI floated,
  transceivers to standby. Faults: ignition low, bus-off on any of the three
  controllers (latched in the SCE interrupt, since auto bus-off recovery can
  clear it within ~3 ms), no frame on either Chassis CAN side for 250 ms (RX
  interrupt dead, or that side's bus dead), a forwarding TX queue overflow
  (frames lost), and the coil and probe faults above.
- In `FAULT`, with ignition up, a sense still reading low 2 ms after the
  release means the switches are stuck closed (a failure after a passing
  self-test): `SUP_F_STUCK` is added to the original fault bits and the stuck
  policy below runs once, exactly as before engaging: transceivers back on,
  probe with the switches off, bypass open → `PASSTHRU`, closed → back to
  `FAULT` for good. A TX overflow that caused the original fault doesn't count
  against the probe.
- `FAULT` lasts until power is cycled (IGN off and on): the car stays stock
  for the rest of the drive instead of retrying on a flaky bus. The heartbeat
  stops, so openpilot's panda rx check drops controls within about 1 s.

### Stuck policy (`SUP_STUCK_POLICY_PASSTHRU`, gw_supervisor.h)

"Both off reads low" has two causes the sense can't tell apart: both FETs
shorted (relays **held**, Chassis CAN split, only the gateway can join it) or
no coil supply (+5V_IGN or both coils missing: relays **released**, bypass
joined). Default (`1`): run the probe with both switches still off.

- Bypass open (held relays) → `PASSTHRU`: forward every frame both ways,
  unmodified (the engine never runs), so the car keeps a stock-equivalent bus.
  No heartbeat: openpilot only checks that the heartbeat is present, so silence
  is how it learns of the fault, and it never offers longitudinal through a
  gateway that won't substitute. The ordinary faults still apply; a sense
  going **high** (switches recovered: relays released, bypass rejoined) stops
  forwarding at once (`SUP_F_DROP`), as does a TX overflow, the symptom of
  forwarding onto a joined bus.
- Bypass closed (released relays) → `FAULT` (`SUP_F_STUCK | SUP_F_BYPASS`):
  stay out, never forward.
- Ignition sense below 8 V (`SUP_IGN_MIN_MV`, the engage threshold) for
  20 ms continuously (`SUP_IGN_DEBOUNCE_MS`; shorter dips are ignored) stops
  forwarding in the pass it crosses, in `PASSTHRU` as everywhere else: losing IGN takes +5V_IGN with it, the held
  relays release, and the bypass rejoins the bus.
- **Residual case:** +5V_IGN lost while IGN stays up (buck failure, open coil
  feed). The relays release onto the rejoined bus, but the coil sense then
  reads 0 V, the same "low" as held relays, and the ignition sense is still
  fine, so nothing flags it directly. Forwarding onto a joined bus echoes every
  frame back to the other controller, which then forwards it again; the TX
  queues overflow within milliseconds (`SUP_F_FWD`), and a stalled side trips
  `SUP_F_STALL`. Those two are the only backstop; until one trips, the car's
  bus carries duplicated frames.

Build with `-DSUP_STUCK_POLICY_PASSTHRU=0` to latch `FAULT` on any stuck
reading without probing (the car then has a split, unbridged bus if the relays
really are held).

**Why the kick is in the main loop.** The forwarding runs in the CAN RX
interrupts, which keep firing even if the main loop is dead; a kick from an
interrupt (or a timer) would keep the relay engaged with no supervisor running.
The kick sits inside `sup_step()`, and only in a pass where every health input
is good. If the main loop stalls, nothing kicks: the internal IWDG (50 ms) or
the TPS3828 (0.9–2.5 s) pulls NRST, and NRST is the AND gate's second input, so
the relay drops in hardware. If the interrupts stall instead, the RX counters
stop and the supervisor faults within 250 ms.

## Flashing

The images are headless (no USB stack), so `Panda().flash()` and the
bootstub's soft flasher can't reach them. Flash through the STM32 ROM
bootloader (DFU) or SWD.

**DFU (USB).** Unplug the harness first: the ROM bootloader also listens on
CAN2 (PB5 RX), and traffic there can make it pick CAN instead of USB. Hold the
**DFU** button (SW1; or bridge the `BOOT0` pad to
`3V3`) while plugging in USB-C, or while shorting the `NRST` pad to `GND`
briefly. The board enumerates as `0483:df11` (STM32 BOOTLOADER). On the Ocelot
Pro, hold SW1 while plugging in. Then:

```sh
nix shell nixpkgs#dfu-util
dfu-util -d 0483:df11 -a 0 -s 0x08004000 -D result/leaf_gw_board.bin.signed
dfu-util -d 0483:df11 -a 0 -s 0x08000000:leave -D result/bootstub.bin
```

(Ocelot: `leaf_gw.bin.signed` instead.) In ROM DFU, PB12 and PC8 are high-Z
(their pull-downs hold both coil switches off) and WDI floats (the TPS3828 is disabled), so the
board stays in DFU without resetting.

**SWD.** Pads `SWDIO`, `SWCLK`, `NRST`, `3V3`, `GND` (the `BOOT0` pad sits
with them). With an ST-Link:

```sh
nix shell nixpkgs#openocd
openocd -f interface/stlink.cfg -f target/stm32f4x.cfg \
  -c "program result/bootstub.bin 0x08000000" \
  -c "program result/leaf_gw_board.bin.signed 0x08004000 verify reset exit"
```

A breakpoint while the relay is engaged stops the kicks, so the TPS3828 resets
the MCU after 0.9–2.5 s (and the IWDG after 50 ms unless frozen; see
`BRINGUP.md`). In `WAIT` WDI floats and breakpoints are safe.

## Dev image: `leaf_gw_dev` (Ocelot, USB)

`nix build .#ocelot-firmware` also builds `leaf_gw_dev.bin.signed`: the Ocelot
gateway with a USB panda interface (`-DTGW_USB`) for bench work. **Never for a
car**: it puts a USB stack beside the brake path, and there's no board variant.
The `leaf_gw` and `leaf_gw_board` images are byte-identical with or without it.

What it adds, all through `tools/leaf_gw_dev.py`:

- `status` / `watch N`: version (`leaf-gw-dev`) and a decoded status (request
  `0xe5`, 40 bytes, v1): supervisor state and time in it, forwarding /
  substituting, RX counts per Chassis CAN side, TX-queue overflows
  (`fwd_errs`), USB stream drops, fault code, and openpilot's last request.
- `candump N`: every frame received on all three buses, candump format
  (`can0` ADAS side, `can1` car side, `can2` V-CAN tap); pipe it into
  `tools/leaf_iccan_check.py`.
- `bootloader`: reboot into the ROM bootloader (request `0xd1`), so reflashing
  needs no SW1. Also works on stock chimera.

Receive-only: anything the host sends on the CAN endpoint is ignored, so a USB
bug can't put a frame on a bus.

Flash it like the other images (`leaf_gw_dev.bin.signed` at `0x08004000`,
`bootstub.bin` at `0x08000000:leave`). With nothing on H1 it sits in `WAIT` and
`fwd_errs` climbs about 50 a second: the heartbeat goes out on V-CAN with no node
there to ACK it (see `BRINGUP.md`, adapter C).

## Stock RetroPilot firmware on the Ocelot (bench / CAN capture)

For using the Ocelot as a panda-API device (Cabana, `panda` Python) rather than
as the gateway, `nix build .#ocelot-chimera` builds RetroPilot's stock `chimera`
app and bootstub from the pinned ocelot tree. Flash it over ROM DFU like our
images: `chimera.bin.signed` at `0x08004000`, then `bootstub.bin` at
`0x08000000:leave`. It enumerates as `bbaa:ddcc` "RetroPilot Chimera".

**It needs `-fcommon`.** Every stock RetroPilot app defines
`uint32_t enter_bootloader_mode;` in its `main.c`, and the linker script places the
same name at `0x2001FFFC`, where the bootstub writes `BOOT_NORMAL`. GCC 10 and later
default to `-fno-common`, so the app gets its own `.bss` copy instead and reaches
it through a section anchor (the symbol table still says `0x2001FFFC`, the code
reads elsewhere). The app's `early()` sees 0, calls `NVIC_SystemReset()`, and the
board loops bootstub → app → reset about once a second, silent on USB. Found on our
Ocelot on 2026-12-06 with markers written to flash and read back over DFU. RetroPilot's
own builds use an older GCC, which defaults to `-fcommon`. Our `leaf_gw` and
`leaf_gw_board` images don't define the variable and aren't affected.

`check_boot_flag.py` guards this in both firmware derivations: it disassembles
each app's `early()` and fails the build unless the code loads `0x2001fffc`
(it fails on a stock build without `-fcommon`).

On our Ocelot Pro the USB-C plug works one way up only, and only some ports of
our dock connect it; if nothing shows on USB at all (not even an error), flip the
plug or change port before suspecting the firmware.

## Headless vs USB

`gw_panda.c` builds **headless** by default: it stubs the serial `puts`/`puth`
and the USB TX-pacing hooks the pedal-core `can.h` expects, so no USB device
stack is pulled in. Define `TGW_USB` and include `drivers/uart.h` +
`drivers/usb.h` (and the `usb_cb_*` callbacks, see `smart_dsu/main.c`) if you
want Cabana over USB or a USB control link instead of CAN3.

## Fail-open relay on the Ocelot

The Ocelot has **no onboard fail-open relay** and no external watchdog. Wire an
external normally-closed relay on the Chassis CAN cut, driven from PB12
(`sup_hw_relay` in `gw_panda.c`; change the pin to match your wiring, H4/H5 or
an IGN_OUT-gated FET). De-energized (reset / brown-out / IWDG trip) it must
connect ADAS↔chassis directly. The Ocelot build has no ignition sense (PA1 is
its IGN_OUT output), so it treats ignition as always on. See
`../../HARDWARE.md`.
