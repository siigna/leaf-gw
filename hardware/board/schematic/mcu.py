"""STM32F413RGT6 (SPEC.md "MCU"), pins as the Ocelot gateway
(RetroPilot firmware/boards/gateway.h): CAN1 PB8/PB9, CAN2 PB5/PB6,
CAN3 PA8/PA15, standby PC1/PC13/PA0, IGN PA1, relay PB12. Our picks:
watchdog kick PC6, status LED PC7, second relay switch PC8, coil sense PB0,
SWO PB3. None of PC8/PB0/PB3 is a ROM bootloader pin (AN2606 Rev 71 table 88).
"""

from skidl import Net

from nets import nc
from parts import nobom, part

SIGNALS = {
    "PB8": "CAN1_RX", "PB9": "CAN1_TX",
    "PB5": "CAN2_RX", "PB6": "CAN2_TX",
    "PA8": "CAN3_RX", "PA15": "CAN3_TX",
    "PC1": "CAN1_STB", "PC13": "CAN2_STB", "PA0": "CAN3_STB",
    "PA1": "IGN_SENSE", "PB12": "RELAY_EN", "PC8": "RELAY_EN2", "PB0": "COIL_SENSE",
    "PC6": "WDT_KICK", "PC7": "LED_STATUS",
    "PA11": "USB_DM", "PA12": "USB_DP",
    "PA13": "SWDIO", "PA14": "SWCLK", "PB3": "SWO",
    "PA10": "BL_USART1_RX", "PB4": "BL_I2C3_SDA",
    "PH0": "HSE_IN", "PH1": "HSE_OUT",
    "PB2": "BOOT1",
}


def cap(key, net, gnd):
    c = part(key)
    c[1] += net
    c[2] += gnd


def build(n):
    u = part("MCU", ref="U1")
    for pin, net in SIGNALS.items():
        u[pin] += getattr(n, net)
    for pin in u.pins:
        if pin.name in ("VDD", "VBAT", "VDDA"):
            pin += n.P3V3
        elif pin.name in ("VSS", "VSSA"):
            pin += n.GND
    vcap = Net("VCAP_1")
    u["VCAP_1"] += vcap
    cap("C_4u7", vcap, n.GND)  # VCAP_1: 4.7 uF low-ESR (STM32F413 datasheet, VCAP_1 note)
    u["NRST"] += n.NRST
    u["BOOT0"] += n.BOOT0

    # decoupling: 100 nF per VDD pin (4) + VBAT + VDDA, bulk 4.7 uF, VDDA 1 uF
    for _ in range(6):
        cap("C_100n", n.P3V3, n.GND)
    cap("C_4u7", n.P3V3, n.GND)
    cap("C_1u", n.P3V3, n.GND)

    # HSE 8 MHz, CL 20 pF: 2 x (20 - ~5 pF stray) = 30 pF
    y = part("Y_8M", ref="Y1")
    y[1] += n.HSE_IN
    y[2] += n.HSE_OUT
    cap("C_30p", n.HSE_IN, n.GND)
    cap("C_30p", n.HSE_OUT, n.GND)

    # reset: 10k pull-up (the watchdog output is open drain), 10 nF: small enough that
    # the MCU's own 20 us reset pulse pulls NRST below VIL (DS11581 fig. 37 note 2),
    # so its internal resets also reach the relay's AND gate
    r = part("R_10k")
    r[1] += n.P3V3
    r[2] += n.NRST
    cap("C_10n", n.NRST, n.GND)

    # boot: BOOT0 pulled down, button to 3V3 for ROM DFU; BOOT1 (PB2) low
    for net in (n.BOOT0, n.BOOT1):
        r = part("R_10k")
        r[1] += net
        r[2] += n.GND
    sw = part("SW_push", ref="SW1", value="DFU")
    sw[1] += n.P3V3
    sw[2] += n.BOOT0

    # status LED
    r = part("R_1k")
    r[1] += n.LED_STATUS
    r[2] += n.LED_STATUS_A
    led = part("LED_red", value="STATUS")
    led["A"] += n.LED_STATUS_A
    led["K"] += n.GND

    # SWD + boot test pads
    for name, net in (("SWDIO", n.SWDIO), ("SWCLK", n.SWCLK), ("NRST", n.NRST),
                      ("3V3", n.P3V3), ("GND", n.GND), ("BOOT0", n.BOOT0)):
        tp = nobom("TP", name)
        tp[1] += net

    used = set(SIGNALS)
    for pin in u.pins:
        if pin.name.startswith("P") and pin.name not in used:
            nc(pin, "spare GPIO")


def build_boot_and_tc2030(n):
    """Bootloader pull-ups and the TC2030 pads; built last (see board.py)."""
    # ROM bootloader (AN2606 Rev 71 sec. 4.3, table 88): it scans USART1 RX (PA10, no pull)
    # and I2C3 (SCL = PA8 = CAN3_RX, which toggles with V-CAN; SDA = PB4, no pull) before
    # USB. Hold both RX/SDA high so noise can't select them and stall DFU.
    for ref, net in (("R25", n.BL_USART1_RX), ("R26", n.BL_I2C3_SDA)):
        r = part("R_10k", ref=ref)
        r[1] += n.P3V3
        r[2] += net

    # Tag-Connect TC2030-NL (ARM Cortex pinout), bare pads beside TP1-TP5
    tc = nobom("TC2030", "SWD", ref="J4")
    tc[1] += n.P3V3
    tc[2] += n.SWDIO
    tc[3] += n.NRST
    tc[4] += n.SWCLK
    tc[5] += n.GND
    tc[6] += n.SWO
