#!/usr/bin/env python3
"""Prove test_gw_supervisor bites: each mutant of gw_supervisor.{c,h} must FAIL it.

Each mutation is one or more exact text replacements (each must match once across both files, so a refactor that
moves the text fails here loudly instead of silently testing nothing).
Usage: tools/mutate_supervisor.py   (from the repo root; needs cc)
"""
import os
import shutil
import subprocess
import sys
import tempfile

MUTANTS = [
    ("forward switched after the relay (fault order)", [
        ("    sup_hw_forward((s->st == SUP_ENGAGED) || (s->st == SUP_PASSTHRU), s->st == SUP_ENGAGED);\n    if (relay) {",
         "    if (relay) {"),
        ("    sup_hw_xcvr(s->st != SUP_FAULT);",
         "    sup_hw_forward((s->st == SUP_ENGAGED) || (s->st == SUP_PASSTHRU), s->st == SUP_ENGAGED);\n"
         "    sup_hw_xcvr(s->st != SUP_FAULT);")]),
    ("forwarding starts with the relay (no settle, no probe)",
     "sup_hw_forward((s->st == SUP_ENGAGED) ||", "sup_hw_forward(relay ||"),
    ("relay energized before the watchdog is armed",
     "            kick(s, now_ms);\n        }\n        sup_hw_relay(true);",
     "        }\n        sup_hw_relay(true);\n        if (s->kick_armed) { kick(s, now_ms); }"),
    ("kick period 10x too slow", ">= SUP_KICK_MS)", ">= (SUP_KICK_MS * 10u))"),
    ("kick level never toggles", "s->kick_level = !s->kick_level;", "s->kick_level = true;"),
    ("watchdog not disarmed on release", "            sup_hw_kick_release();\n", ""),
    ("ignition ignored", "if (!in->ign && ", "if (false && "),
    ("ignition not debounced (one low sample faults)",
     " && ((uint32_t)(now_ms - s->t_ign_good) >= SUP_IGN_DEBOUNCE_MS)) { f |= SUP_F_IGN; }", ") { f |= SUP_F_IGN; }"),
    ("ignition debounce wrong direction (< instead of >=)",
     "(now_ms - s->t_ign_good) >= SUP_IGN_DEBOUNCE_MS)", "(now_ms - s->t_ign_good) < SUP_IGN_DEBOUNCE_MS)"),
    ("ignition debounce clock tracks the wrong samples",
     "if (in->ign) { s->t_ign_good = now_ms; } else { s->t_ign_low = now_ms; }",
     "if (!in->ign) { s->t_ign_good = now_ms; } else { s->t_ign_low = now_ms; }"),
    ("ignition debounce not wrap-safe", "(now_ms - s->t_ign_good) >= SUP_IGN_DEBOUNCE_MS)",
     "(now_ms >= (s->t_ign_good + SUP_IGN_DEBOUNCE_MS)))"),
    ("engage gate not debounced", " &&\n                ((uint32_t)(now_ms - s->t_ign_low) >= SUP_IGN_DEBOUNCE_MS)) {", ") {"),
    ("bus-off ignored", "if (in->bus_off)", "if (false)"),
    ("RX stall ignored", "return seen && ((uint32_t)(now_ms - t) <= SUP_RX_STALE_MS);", "return true;"),
    ("car-side stall ignored", " || !fresh(s->car_seen, s->t_car, now_ms)", ""),
    ("stall check not wrap-safe", "((uint32_t)(now_ms - t) <= SUP_RX_STALE_MS)", "(now_ms <= (t + SUP_RX_STALE_MS))"),
    ("TX overflow ignored", "if (in->fwd_errs != s->fwd_errs)", "if (false)"),
    ("fault not latched", "        case SUP_WAIT:", "        case SUP_FAULT:\n        case SUP_WAIT:"),
    # "no transceiver settle" is equivalent now: WAIT is only entered at boot, where the
    # 20 ms ignition gate (> the 10 ms settle) already holds engaging back.
    ("transceivers stay on in fault", "sup_hw_xcvr(s->st != SUP_FAULT);", "sup_hw_xcvr(true);"),
    ("heartbeat kept in fault", "return s->fault == 0u;", "return true;"),
    ("wrong IGN divider", "122u) / (4095u * 22u)", "133u) / (4095u * 33u)"),   # the old 100k/33k board
    # --- coil self-test ---
    ("self-test skipped", "uint16_t t = s->coil ? self_test(s, now_ms) : 0u;", "uint16_t t = 0u;"),
    ("self-test step a (both off) skipped",
     "    int c = coil_class(sup_hw_coil_pulse(false, false));\n    if (c == COIL_LOW) { return SUP_F_STUCK; }\n"
     "    if (c == COIL_MID) { return SUP_F_COIL; }\n    c = coil_class(sup_hw_coil_pulse(false, true));",
     "    int c = coil_class(sup_hw_coil_pulse(false, true));"),
    ("self-test step b (Q2 only) skipped",
     "    c = coil_class(sup_hw_coil_pulse(false, true));       /* Q2 only */\n"
     "    if (c == COIL_LOW) { return SUP_F_Q1; }\n    if (c == COIL_MID) { return SUP_F_COIL; }\n", ""),
    ("self-test step c (Q1 only) skipped",
     "    c = coil_class(sup_hw_coil_pulse(true, false));       /* Q1 only */\n"
     "    if (c == COIL_LOW) { return SUP_F_Q2; }\n", ""),
    ("self-test pulses both FETs in step c",
     "sup_hw_coil_pulse(true, false)", "sup_hw_coil_pulse(true, true)"),
    ("Q1/Q2 fault bits swapped", "if (c == COIL_LOW) { return SUP_F_Q1; }", "if (c == COIL_LOW) { return SUP_F_Q2; }"),
    ("self-test mid-range reading passes",
     "    if (c == COIL_LOW) { return SUP_F_Q2; }\n    if (c == COIL_MID) { return SUP_F_COIL; }",
     "    if (c == COIL_LOW) { return SUP_F_Q2; }"),
    ("Q1 pulse before the watchdog is armed",
     "    kick(s, now_ms);   /* watchdog armed before PB12 ever rises */\n", ""),
    ("high threshold off by one (>=)", "if (raw > SUP_COIL_HIGH_RAW)", "if (raw >= SUP_COIL_HIGH_RAW)"),
    ("low threshold off by one (<=)", "if (raw < SUP_COIL_LOW_RAW)", "if (raw <= SUP_COIL_LOW_RAW)"),
    ("high threshold at the low one", "if (raw > SUP_COIL_HIGH_RAW)", "if (raw > SUP_COIL_LOW_RAW)"),
    # --- coil sense while running ---
    ("coil drop while engaged ignored", "if (c == COIL_HIGH) { return SUP_F_DROP; }", "if (false) { return SUP_F_DROP; }"),
    ("coil mid-range while engaged ignored",
     "    if (c == COIL_HIGH) { return SUP_F_DROP; }\n    if (c == COIL_MID) { return SUP_F_COIL; }",
     "    if (c == COIL_HIGH) { return SUP_F_DROP; }"),
    ("coil confirm wait 100x too long", "< SUP_COIL_ON_MS)))", "< (SUP_COIL_ON_MS * 100u))))"),
    ("stuck-low after release not flagged", "                s->fault |= SUP_F_STUCK;\n", ""),
    ("stuck after release: no probe", "                    start_probe(s, now_ms, in);\n                }\n            }\n            break;",
     "                }\n            }\n            break;"),
    ("stuck after release: probes again and again", "if (s->coil && in->ign && ((s->fault & SUP_F_STUCK) == 0u) &&", "if (s->coil && in->ign &&"),
    ("stuck after release: old overflow refaults the probe", "                    s->fwd_errs = in->fwd_errs;   /* an old overflow", "                    /* an old overflow"),
    ("passthrough ignores ignition loss", "            f |= coil_on_faults(s, now_ms, in);\n",
     "            f |= coil_on_faults(s, now_ms, in);\n            if (s->st == SUP_PASSTHRU) { f &= (uint16_t)~SUP_F_IGN; }\n"),
    ("stuck-low checked without ignition", "if (s->coil && in->ign && ", "if (s->coil && "),
    # --- bypass-opened probe ---
    ("probe skipped (forward after settle)",
     "start_probe(s, now_ms, in);   /* contacts have moved: prove it */", "enter(s, SUP_ENGAGED, now_ms);"),
    ("probe result ignored", "if ((s->st == SUP_PROBING) && in->shared) {", "if (false) {"),
    ("probe needs no frames", ") >= SUP_PROBE_FRAMES) &&\n", ") >= 0u) &&\n"),
    ("probe car-side frames not required", "                       ((uint32_t)(in->car_rx - s->probe_car) >= SUP_PROBE_FRAMES)) {",
     "                       true) {"),
    ("probe deadline ignored", "if ((s->st == SUP_PROBING) && ((uint32_t)(now_ms - s->t_state) >= SUP_PROBE_MAX_MS)) {", "if (false) {"),
    ("probe armed every pass (map cleared)", "if (probe != s->probe_on) {", "if (true) {"),
    ("probe map side not checked", "if ((p->seen[(side & 1u) ^ 1u][w] & m) != 0u) {", "if ((p->seen[side & 1u][w] & m) != 0u) {"),
    ("probe drops 29-bit ids", "    uint32_t w = (id >> 5) & 63u;", "    if (id > 0x7FFu) { return; }\n    uint32_t w = (id >> 5) & 63u;"),
    # --- SUP_STUCK_POLICY_PASSTHRU ---
    ("stuck policy off (always FAULT)", "#define SUP_STUCK_POLICY_PASSTHRU 1", "#define SUP_STUCK_POLICY_PASSTHRU 0"),
    ("stuck: pass through without the probe",
     "                    s->fault = SUP_F_STUCK;   /* probe with the switches off */\n                    start_probe(s, now_ms, in);",
     "                    s->fault = SUP_F_STUCK;\n                    enter(s, SUP_PASSTHRU, now_ms);"),
    ("stuck: probe energizes the relays", " && ((s->fault & SUP_F_STUCK) == 0u));", ");"),
    ("stuck: bypass open -> ENGAGED (substitutes)",
     "((s->fault & SUP_F_STUCK) != 0u) ? SUP_PASSTHRU : SUP_ENGAGED", "SUP_ENGAGED"),
    ("passthrough substitutes", "(s->st == SUP_PASSTHRU), s->st == SUP_ENGAGED);", "(s->st == SUP_PASSTHRU), true);"),
    ("passthrough keeps the heartbeat", "return s->fault == 0u;", "return s->st != SUP_FAULT;"),
    ("passthrough ignores coil high", "        case SUP_PASSTHRU:\n            f |= coil_on_faults(s, now_ms, in);",
     "        case SUP_PASSTHRU:\n            if (s->st != SUP_PASSTHRU) { f |= coil_on_faults(s, now_ms, in); }"),
    ("passthrough ignores ordinary faults", "            if (f != 0u) {\n                fault(s, f, now_ms);",
     "            if ((f != 0u) && ((s->st != SUP_PASSTHRU) || ((f & SUP_F_DROP) != 0u))) {\n                fault(s, f, now_ms);"),
]


def main() -> int:
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    srcs = {f: open(os.path.join(root, f)).read() for f in ("gw_supervisor.c", "gw_supervisor.h")}
    cc = os.environ.get("CC", "cc")
    bad = 0
    with tempfile.TemporaryDirectory() as tmp:
        for name, *edits in MUTANTS:
            edits = edits[0] if len(edits) == 1 else [tuple(edits)]
            if any(sum(src.count(old) for src in srcs.values()) != 1 for old, _ in edits):
                print(f"MUTANT TEXT NOT FOUND ONCE: {name}")
                bad += 1
                continue
            m = dict(srcs)
            for old, new in edits:
                m = {f: src.replace(old, new) for f, src in m.items()}
            for f, src in m.items():
                open(os.path.join(tmp, f), "w").write(src)
            # the test too, so its #include "gw_supervisor.h" finds the mutated header
            shutil.copy(os.path.join(root, "test_gw_supervisor.c"), tmp)
            exe = os.path.join(tmp, "t")
            r = subprocess.run([cc, "-std=c11", os.path.join(tmp, "gw_supervisor.c"),
                                os.path.join(tmp, "test_gw_supervisor.c"), "-o", exe], capture_output=True, text=True)
            if r.returncode != 0:
                print(f"MUTANT DID NOT BUILD: {name}\n{r.stderr}")
                bad += 1
                continue
            r = subprocess.run([exe], capture_output=True, text=True, timeout=60)
            if r.returncode == 0:
                print(f"SURVIVED: {name}")
                bad += 1
            else:
                first = next((ln for ln in r.stdout.splitlines() if ln.startswith("FAIL")), "")
                print(f"killed: {name}  ({first.strip()})")
    print(f"{len(MUTANTS) - bad}/{len(MUTANTS)} mutants killed")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
