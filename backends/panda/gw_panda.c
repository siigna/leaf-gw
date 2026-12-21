/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Stephen Bouche. See LICENSE and ATTRIBUTION.md. */
/* gw_panda.c -- comma-panda / RetroPilot Ocelot firmware entry for the Leaf
 * Chassis CAN gateway. Two boards, picked at build time:
 *   Ocelot Pro (STM32F413, 3x TJA1042)       scons project leaf_gw
 *   the leaf-gw board (hardware/board)        scons project leaf_gw_board
 *                                             (-DLEAF_GW_BOARD, boards/leaf_gw.h)
 *
 * !!! UNTESTED ON HARDWARE, BENCH-ONLY. Validate the 0x2B0/0x1C3 layouts on a
 * real ZE1 (tracker issue #5) and prove the fail-open relay reverts to stock on
 * reset/power-loss before this touches a car anyone drives. !!!
 *
 * Shape follows the RetroPilot ocelot `smart_dsu` MITM reference (comma panda,
 * MIT): bare-metal, interrupt-driven. Unlike the FreeRTOS backends this does
 * use a blocking HAL seam -- it calls the pure, host-tested core
 * (leaf_gw.c, gw_engine.c) directly from the CAN RX interrupts, which is how
 * panda-class firmware forwards frames.
 *
 * Bus map (Ocelot H1): CAN1 = ADAS side (bus 0), CAN2 = chassis side (bus 1),
 *                      CAN3 = V-CAN tap: reads openpilot's real 0x2B0/0x1C3.
 *
 * Fail-open: a normally-closed relay on the Chassis CAN cut joins ADAS<->chassis
 * when de-energized (reset/brown-out/IWDG trip). On the leaf-gw board it is
 * onboard and also gated by a TPS3828 watchdog; the Ocelot has none, so wire an
 * external one to PB12 (see ../../HARDWARE.md). gw_supervisor.c sequences it:
 * transceivers -> coil self-test -> relays -> coil sense low -> bypass-opened
 * probe -> forwarding; on a fault, forwarding off -> relays off. See README
 * "Relay, watchdog and faults" (and SUP_STUCK_POLICY_PASSTHRU).
 */
#include "../config.h"
#include "libc.h"

#include "main_declarations.h"
#include "critical.h"
#include "faults.h"

#include "drivers/registers.h"
#include "drivers/interrupts.h"
#include "drivers/llcan.h"
#include "drivers/llgpio.h"
#include "drivers/adc.h"

#include "board.h"

#include "drivers/clock.h"
#include "drivers/timer.h"

#include "gpio.h"
#include "crc.h"

/* Project-local CUT-DOWN CAN driver (no GMLAN/USB bulk), as every RetroPilot
 * pedal-like core ships one. Copy smart_dsu/can.h into this project dir as
 * can.h -- see README. It must come after board.h (board typedef, CAN_MODE_*)
 * and provides can_send/process_can/can_sce/can_init_all.
 *
 * That can.h assumes a USB-attached panda: process_can() resumes the USB OUT
 * endpoint after draining the TX queue. This gateway is headless/inline, so
 * stub those two USB hooks to no-ops. To build a USB panda instead (Cabana,
 * USB control link), define TGW_USB and include drivers/uart.h + drivers/usb.h
 * here, and provide the usb_cb_* callbacks (see smart_dsu/main.c). */
#ifndef TGW_USB
#define MAX_CAN_MSGS_PER_BULK_TRANSFER 0x100U
static void usb_outep3_resume_if_paused(void) { }
#else
/* DEV BUILD (scons project leaf_gw_dev, Ocelot only): a USB panda interface for
 * bench work. Never for a car: it puts a USB stack beside the brake path. */
  #include "drivers/uart.h"
  #include "drivers/usb.h"
#endif
#include "can.h"

#include "gw_engine.h"
#include "gw_supervisor.h"
#ifdef LEAF_GW_BOARD
  #include "boards/leaf_gw.h"
#endif

/* Headless: no serial console. The board/harness headers log through these;
 * stub them to no-ops. (drivers/uart.h defines the real ones -- include it
 * under TGW_USB if you want debug output.) */
#ifndef TGW_USB
void puts(const char *a) { (void)a; }
void puth(unsigned int i) { (void)i; }
void puth2(unsigned int i) { (void)i; }
#endif

/* --- configuration ------------------------------------------------------- */
#define OP_TIMEOUT_MS 50U     /* fail-open if no command within this window    */

/* openpilot's desired request. It arrives on CAN3 (the V-CAN tap) as the REAL
 * Leaf ADAS frames 0x2B0 (propulsion/regen) and 0x1C3 (friction brake) -- the
 * same formats the stock ADAS unit uses -- so the gateway hands them to
 * gw_on_op_frame, which decodes them and ages each id on its own. The engine
 * re-stamps the stock rolling counter + checksum when it substitutes onto
 * Chassis CAN, so openpilot's own counter here is ignored. */
static gw_state S;
static sup_t SUP;

/* Set by the main loop (sup_hw_forward), read by the RX interrupts. Main never
 * preempts an ISR, so once it writes false no new chassis frame is queued. */
static volatile bool fwd_on = false;
static volatile bool sub_on = false;    /* engine may substitute (off: copy unmodified) */
/* Bypass-opened probe (gw_supervisor.h sup_probe_t): armed by the main loop,
 * filled by the two Chassis CAN RX ISRs while nothing is forwarded. */
static volatile bool probe_on = false;
static sup_probe_t PROBE;
/* RX liveness and bus-off, written by the ISRs, read by the supervisor. */
static volatile uint32_t adas_rx_cnt = 0U;
static volatile uint32_t car_rx_cnt = 0U;
static volatile bool bus_off_seen = false;

static inline uint32_t now_ms(void) { return TIM2->CNT; } /* TIM2 = 1 kHz, wraps at 2^32 ms */

/* ---- supervisor hardware seam ---- */
void sup_hw_forward(bool on, bool substitute) {
  static bool was_on = false;
  sub_on = on && substitute;
  fwd_on = on;
  if (was_on && !on) {
    /* drop chassis frames still queued, so none goes out after the relay rejoins the bus */
    can_clear(&can_tx1_q);
    can_clear(&can_tx2_q);
    llcan_clear_send(CAN1);
    llcan_clear_send(CAN2);
  }
  was_on = on;
}

void sup_hw_xcvr(bool on) {
  for (uint8_t i = 1U; i <= 3U; i++) {
    current_board->enable_can_transceiver(i, on);
  }
}

void sup_hw_led(bool on) { current_board->set_led(LED_GREEN, on); }

void sup_hw_probe(bool on) {
  ENTER_CRITICAL();
  if (on) { sup_probe_clear(&PROBE); }
  probe_on = on;
  EXIT_CRITICAL();
}

#ifdef LEAF_GW_BOARD
void sup_hw_relay(bool on) { leaf_gw_relay(on); }
void sup_hw_kick(bool level) { leaf_gw_kick(level); }
void sup_hw_kick_release(void) { leaf_gw_kick_release(); }
uint32_t sup_hw_coil_pulse(bool q1, bool q2) { return leaf_gw_coil_pulse(q1, q2); }
static bool ign_ok(void) { return leaf_gw_check_ignition(); }
static uint32_t coil_raw(void) { return leaf_gw_coil_raw(); }
#define COIL_SENSE true
#else
/* Ocelot: external relay on PB12 (CONFIRM for your wiring: H4/H5 GPIO or an
 * IGN_OUT-gated FET). No external watchdog, no ignition sense (PA1 is IGN_OUT
 * there, an output). */
void sup_hw_relay(bool on) { set_gpio_output(GPIOB, 12, on); }
void sup_hw_kick(bool level) { UNUSED(level); }
void sup_hw_kick_release(void) { }
/* no second switch and no coil sense: sup_init(.., false) never calls this */
uint32_t sup_hw_coil_pulse(bool q1, bool q2) { UNUSED(q1); UNUSED(q2); return 0U; }
static bool ign_ok(void) { return true; }
static uint32_t coil_raw(void) { return 0U; }
#define COIL_SENSE false
#endif

#ifdef TGW_USB
/* Copy every received frame to the USB stream (panda bulk EP1 format: the bus
 * number in RDTR bits 4..7). Receive-only: the host can't send on any bus. */
static volatile uint32_t usb_rx_drops = 0U;
static void usb_tap(const CAN_FIFOMailBox_TypeDef *mb, uint8_t bus) {
  CAN_FIFOMailBox_TypeDef c;
  c.RIR = mb->RIR;
  c.RDTR = (mb->RDTR & 0xFFFF000FU) | ((uint32_t)bus << 4);
  c.RDLR = mb->RDLR;
  c.RDHR = mb->RDHR;
  if (!can_push(&can_rx_q, &c)) { usb_rx_drops++; }
}
#define USB_TAP(mb, bus) usb_tap((mb), (bus))
#else
#define USB_TAP(mb, bus) ((void)0)
#endif

/* Copy a received frame (id, IDE/RTR, DLC, data) into a TX mailbox. */
static void rx_to_tx(const CAN_FIFOMailBox_TypeDef *mb, CAN_FIFOMailBox_TypeDef *m) {
  m->RIR = (mb->RIR & 0xFFFFFFFEU) | 1U;   /* same id/IDE/RTR, TXRQ */
  m->RDTR = mb->RDTR & 0xFU;              /* DLC */
  m->RDLR = mb->RDLR;
  m->RDHR = mb->RDHR;
}

/* Build a standard-id TX mailbox from id + len (<= 8) bytes and send it on a bus. */
static void send_std_len(uint32_t id, const uint8_t *p, uint32_t len, uint8_t bus) {
  uint8_t d[8] = {0};
  for (uint32_t i = 0U; i < len; i++) { d[i] = p[i]; }
  CAN_FIFOMailBox_TypeDef m;
  m.RDLR = d[0] | (d[1] << 8) | (d[2] << 16) | ((uint32_t)d[3] << 24);
  m.RDHR = d[4] | (d[5] << 8) | (d[6] << 16) | ((uint32_t)d[7] << 24);
  m.RDTR = len;
  m.RIR = (id << 21) | 1U;   /* std id, TXRQ */
  can_send(&m, bus, false);
}
static void send_std(uint32_t id, const uint8_t d[8], uint8_t bus) { send_std_len(id, d, 8U, bus); }

static void copy_bytes(const CAN_FIFOMailBox_TypeDef *mb, uint8_t out[8]) {
  for (int i = 0; i < 8; i++) out[i] = GET_BYTE(mb, i);
}

/* ADAS side (CAN1): run the gateway, emit toward the chassis (CAN2, bus 1).
 * Frames are always drained and counted (liveness), forwarded only while the
 * supervisor has the relay engaged. */
void CAN1_RX0_IRQ_Handler(void) {
  while ((CAN1->RF0R & CAN_RF0R_FMP0) != 0) {
    CAN_FIFOMailBox_TypeDef *mb = &CAN1->sFIFOMailBox[0];
    adas_rx_cnt++;
    USB_TAP(mb, 0U);
    if (probe_on) { sup_probe_rx(&PROBE, 0U, GET_ADDR(mb)); }
    if (fwd_on) {
      CAN_FIFOMailBox_TypeDef m;
      rx_to_tx(mb, &m);
      if (sub_on && ((mb->RIR & 4U) == 0U) && (GET_LEN(mb) == 8U)) {   /* std, 8 bytes: may substitute */
        uint8_t in[8], out[8];
        copy_bytes(mb, in);
        uint8_t copy[2];
        if (gw_mirror_frame(&S, GET_ADDR(mb), in, copy)) {   /* the ADAS unit's own request, back to it on V-CAN */
          send_std_len(LEAF_ID_MIRROR, copy, 2U, 2);
        }
        if (gw_on_adas_frame(&S, now_ms(), GET_ADDR(mb), in, out) == GW_SUBSTITUTE) {
          m.RDLR = out[0] | (out[1] << 8) | (out[2] << 16) | ((uint32_t)out[3] << 24);
          m.RDHR = out[4] | (out[5] << 8) | (out[6] << 16) | ((uint32_t)out[7] << 24);
        }
      }
      can_send(&m, 1, false);
    }
    CAN1->RF0R |= CAN_RF0R_RFOM0;
  }
}

/* Chassis side (CAN2): pass straight back to ADAS (CAN1, bus 0). */
void CAN2_RX0_IRQ_Handler(void) {
  while ((CAN2->RF0R & CAN_RF0R_FMP0) != 0) {
    car_rx_cnt++;
    USB_TAP(&CAN2->sFIFOMailBox[0], 1U);
    if (probe_on) { sup_probe_rx(&PROBE, 1U, GET_ADDR(&CAN2->sFIFOMailBox[0])); }
    if (fwd_on) {
      CAN_FIFOMailBox_TypeDef m;
      rx_to_tx(&CAN2->sFIFOMailBox[0], &m);
      can_send(&m, 0, false);
    }
    CAN2->RF0R |= CAN_RF0R_RFOM0;
  }
}

/* V-CAN tap (CAN3): openpilot's real 0x2B0 / 0x1C3, fed to gw_on_op_frame;
 * never forwarded. Invalid frames (bad checksum/inverse-copy) are ignored. */
void CAN3_RX0_IRQ_Handler(void) {
  while ((CAN3->RF0R & CAN_RF0R_FMP0) != 0) {
    CAN_FIFOMailBox_TypeDef *mb = &CAN3->sFIFOMailBox[0];
    USB_TAP(mb, 2U);
    uint32_t addr = GET_ADDR(mb);
    uint8_t d[8]; copy_bytes(mb, d);
    gw_on_op_frame(&S, now_ms(), addr, d);
    CAN3->RF0R |= CAN_RF0R_RFOM0;
  }
}

/* TX + bus-error plumbing the can.h driver expects, one set per bus. */
void CAN1_TX_IRQ_Handler(void) { process_can(0); }
void CAN2_TX_IRQ_Handler(void) { process_can(1); }
void CAN3_TX_IRQ_Handler(void) { process_can(2); }
/* Bus-off is latched here: ABOM recovers the controller on its own after
 * 128 x 11 recessive bits, which a main-loop poll of ESR could miss. */
static void sce(CAN_TypeDef *c) {
  if ((c->ESR & CAN_ESR_BOFF) != 0U) { bus_off_seen = true; }
  can_sce(c);
}
void CAN1_SCE_IRQ_Handler(void) { sce(CAN1); }
void CAN2_SCE_IRQ_Handler(void) { sce(CAN2); }
void CAN3_SCE_IRQ_Handler(void) { sce(CAN3); }

void __initialize_hardware_early(void) { early(); }

#ifdef TGW_USB
/* ---- USB callbacks (dev build), after smart_dsu/main.c ---- */
void debug_ring_callback(uart_ring *ring) { (void)ring; }

/* EP1 IN: received CAN frames, up to 4 per transfer */
int usb_cb_ep1_in(void *usbdata, int len, bool hardwired) {
  UNUSED(hardwired);
  CAN_FIFOMailBox_TypeDef *reply = (CAN_FIFOMailBox_TypeDef *)usbdata;
  int ilen = 0;
  while ((ilen < MIN(len / 0x10, 4)) && can_pop(&can_rx_q, &reply[ilen])) { ilen++; }
  return ilen * 0x10;
}
/* EP2 OUT (serial) and EP3 OUT (send CAN) are ignored: receive-only. */
void usb_cb_ep2_out(void *usbdata, int len, bool hardwired) { UNUSED(usbdata); UNUSED(len); UNUSED(hardwired); }
void usb_cb_ep3_out(void *usbdata, int len, bool hardwired) { UNUSED(usbdata); UNUSED(len); UNUSED(hardwired); }
void usb_cb_ep3_out_complete(void) {
  if (can_tx_check_min_slots_free(MAX_CAN_MSGS_PER_BULK_TRANSFER)) { usb_outep3_resume_if_paused(); }
}
void usb_cb_enumeration_complete(void) { is_enumerated = 1; }

static void put_u32(uint8_t *b, uint32_t v) { b[0] = v; b[1] = v >> 8; b[2] = v >> 16; b[3] = v >> 24; }

int usb_cb_control_msg(USB_Setup_TypeDef *setup, uint8_t *resp, bool hardwired) {
  unsigned int resp_len = 0U;
  switch (setup->b.bRequest) {
    case 0xd1:   /* enter ROM bootloader (wValue 0), hardwired only: reflash without SW1 */
      if (hardwired && (setup->b.wValue.w == 0U)) {
        enter_bootloader_mode = ENTER_BOOTLOADER_MAGIC;
        NVIC_SystemReset();
      }
      break;
    case 0xd6: {  /* version string */
      static const char v[] = "leaf-gw-dev";
      for (resp_len = 0U; resp_len < (sizeof(v) - 1U); resp_len++) { resp[resp_len] = (uint8_t)v[resp_len]; }
      break;
    }
    case 0xd8:   /* reset */
      NVIC_SystemReset();
      break;
    case 0xe5:   /* leaf-gw status, v1, little-endian (tools/leaf_gw_dev.py decodes it) */
      ENTER_CRITICAL();
      resp[0] = 1U;                          /* layout version */
      resp[1] = (uint8_t)SUP.st;
      resp[2] = fwd_on ? 1U : 0U;
      resp[3] = sub_on ? 1U : 0U;
      put_u32(&resp[4], now_ms());
      put_u32(&resp[8], SUP.t_state);
      put_u32(&resp[12], adas_rx_cnt);
      put_u32(&resp[16], car_rx_cnt);
      put_u32(&resp[20], can_fwd_errs);
      put_u32(&resp[24], usb_rx_drops);
      resp[28] = (uint8_t)SUP.fault; resp[29] = (uint8_t)(SUP.fault >> 8);
      resp[30] = S.op_accel_active ? 1U : 0U;
      resp[31] = S.op_brake_active ? 1U : 0U;
      put_u32(&resp[32], (uint32_t)S.op_command);
      put_u32(&resp[36], (uint32_t)S.op_pressure);
      EXIT_CRITICAL();
      resp_len = 40U;
      break;
    case 0xf1:   /* clear the CAN RX stream */
      can_clear(&can_rx_q);
      break;
    default:
      break;
  }
  return (int)resp_len;
}
#endif

int main(void) {
  disable_interrupts();

  init_interrupts(true);
  REGISTER_INTERRUPT(CAN1_TX_IRQn,  CAN1_TX_IRQ_Handler,  CAN_INTERRUPT_RATE, FAULT_INTERRUPT_RATE_CAN_1)
  REGISTER_INTERRUPT(CAN1_RX0_IRQn, CAN1_RX0_IRQ_Handler, CAN_INTERRUPT_RATE, FAULT_INTERRUPT_RATE_CAN_1)
  REGISTER_INTERRUPT(CAN1_SCE_IRQn, CAN1_SCE_IRQ_Handler, CAN_INTERRUPT_RATE, FAULT_INTERRUPT_RATE_CAN_1)
  REGISTER_INTERRUPT(CAN2_TX_IRQn,  CAN2_TX_IRQ_Handler,  CAN_INTERRUPT_RATE, FAULT_INTERRUPT_RATE_CAN_2)
  REGISTER_INTERRUPT(CAN2_RX0_IRQn, CAN2_RX0_IRQ_Handler, CAN_INTERRUPT_RATE, FAULT_INTERRUPT_RATE_CAN_2)
  REGISTER_INTERRUPT(CAN2_SCE_IRQn, CAN2_SCE_IRQ_Handler, CAN_INTERRUPT_RATE, FAULT_INTERRUPT_RATE_CAN_2)
  REGISTER_INTERRUPT(CAN3_TX_IRQn,  CAN3_TX_IRQ_Handler,  CAN_INTERRUPT_RATE, FAULT_INTERRUPT_RATE_CAN_3)
  REGISTER_INTERRUPT(CAN3_RX0_IRQn, CAN3_RX0_IRQ_Handler, CAN_INTERRUPT_RATE, FAULT_INTERRUPT_RATE_CAN_3)
  REGISTER_INTERRUPT(CAN3_SCE_IRQn, CAN3_SCE_IRQ_Handler, CAN_INTERRUPT_RATE, FAULT_INTERRUPT_RATE_CAN_3)

#ifdef LEAF_GW_BOARD
  leaf_gw_clock_init();
#else
  clock_init();
#endif
  peripherals_init();
  detect_configuration();
  detect_board_type();
#ifdef LEAF_GW_BOARD
  current_board = &board_leaf_gw;
#endif

  /* 1 kHz free-running millisecond counter (48 MHz APB1 timer clock / 48000),
   * so now_ms() wraps at 2^32 ms like the unsigned differences expect. */
  TIM2->PSC = 48000U - 1U;
  TIM2->CR1 = TIM_CR1_CEN;
  TIM2->EGR = TIM_EGR_UG;

  current_board->init();
#ifdef TGW_USB
  usb_init();
#endif

  /* Chassis CAN is 500 kbit. llcan speed is in 0.1 kbit units (5000 = 500k). */
  llcan_set_speed(CAN1, 5000, false, false);
  llcan_set_speed(CAN2, 5000, false, false);
  llcan_set_speed(CAN3, 5000, false, false);
  llcan_init(CAN1);
  llcan_init(CAN2);
  llcan_init(CAN3);
  /* bus-off interrupts, latched in sce() (llcan_init enables TX/RX only) */
  register_set_bits(&(CAN1->IER), CAN_IER_ERRIE | CAN_IER_BOFIE);
  register_set_bits(&(CAN2->IER), CAN_IER_ERRIE | CAN_IER_BOFIE);
  register_set_bits(&(CAN3->IER), CAN_IER_ERRIE | CAN_IER_BOFIE);

  gw_init(&S, OP_TIMEOUT_MS);
  sup_init(&SUP, now_ms(), COIL_SENSE);   /* transceivers up; relays stay off (stock) */

  watchdog_init();
  enable_interrupts();

  uint32_t hb_last = now_ms();
  uint8_t hb_counter = 0;
  while (1) {
    /* a stalled loop -> IWDG reset (and, once engaged, no WDI kick -> TPS3828
     * reset); either pulls NRST, which drops the relay -> stock */
    watchdog_feed();
    uint32_t now = now_ms();

    /* The external watchdog is kicked only inside sup_step, here: not from an
     * ISR, which could keep running while this loop or forwarding is dead. */
    sup_in in;
    ENTER_CRITICAL();
    in.bus_off = bus_off_seen ||
                 ((CAN1->ESR & CAN_ESR_BOFF) != 0U) ||
                 ((CAN2->ESR & CAN_ESR_BOFF) != 0U) ||
                 ((CAN3->ESR & CAN_ESR_BOFF) != 0U);
    bus_off_seen = false;
    in.adas_rx = adas_rx_cnt;
    in.car_rx = car_rx_cnt;
    in.fwd_errs = can_fwd_errs;
    in.shared = PROBE.shared;
    EXIT_CRITICAL();
    in.ign = ign_ok();
    in.coil_raw = coil_raw();
    sup_step(&SUP, now, &in);

    /* the request copy (0x2F9) is ours to send while openpilot is on the bus and we
     * may substitute. A change is announced at once, around the switch: bit set
     * before the first copy, clear after the last (gw_engine.h). */
    bool mirror = sup_heartbeat(&SUP) && sup_inline(&SUP) && sub_on &&
                  (gw_op_present(&S, now) || gw_handing_back(&S, now));   /* a hand-back still differs from stock */
    bool mirror_edge = mirror != S.mirror;
    if (mirror_edge && !mirror) { gw_set_mirror(&S, false); }

    if (sup_heartbeat(&SUP) && (mirror_edge || ((uint32_t)(now - hb_last) >= LEAF_HB_PERIOD_MS))) {
      /* heartbeat on the V-CAN tap: openpilot only offers / keeps longitudinal
       * while it hears us; silent once faulted, so its rx check drops controls */
      uint8_t hb[8];
      uint8_t status = sup_inline(&SUP) ? LEAF_HB_INLINE : 0U;
      if (sup_inline(&SUP) && (leaf_mode(now, S.last_op_ms, S.engaged, S.timeout_ms) == LEAF_ACTIVE)) {
        status |= LEAF_HB_OP_ACTIVE;
      }
      if (mirror) { status |= LEAF_HB_MIRROR; }
      leaf_hb_encode(hb, status, hb_counter++);
      send_std(LEAF_ID_HEARTBEAT, hb, 2);
      hb_last = now;
    }
    if (mirror_edge && mirror) { gw_set_mirror(&S, true); }
  }
  return 0;
}
