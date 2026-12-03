"""Offline lifecycle check of candidate EOS 30D startup architectures (docs/NORMAL_BOOT_FEASIBILITY.md,
docs/BOOTLOADER_ASSESSMENT_30D.md).

Usage: python3 tools/lifecycle_check.py
Each candidate is a state machine. Every edge carries the evidence for it: EXEC (seen on this body),
RE (read from the 30D 1.0.6 images), PREDICTED (RE + emulation, not seen), SIBLING (another
model), COMMUNITY (public third-party notes, other generations), UNKNOWN. Power loss is injected
at every state: a state that writes flash goes to its declared torn state, any other state goes to
its cold (powered-off) state.

What can happen uses every edge. What counts as recovery uses EXEC edges only, so the check never
assumes that recovery works. Exit 0 only if every expected verdict holds and every negative
control changes the verdict it targets. No firmware image is read; facts are cited per edge.
"""
import copy, heapq, sys

TRUSTED = {"EXEC"}
# Cost of relying on an unverified edge when naming the evidence still needed (weaker = dearer).
LEVELS = {"EXEC": 0, "RE": 1, "PREDICTED": 1, "SIBLING": 2, "COMMUNITY": 2, "UNKNOWN": 3}
SHOOT = {"STOCK", "FLAGGED_STOCK"}          # Canon 1.0.6 runs and shoots
PRISTINE = {"STOCK"}                        # flash as Canon left it
GOAL = "SL_RESIDENT_SHOOTING"               # SL running alongside Canon shooting
BRICK = {"DEAD", "MOD_DEAD"}                # no exit at any evidence level


def S(edges, cold=None, writes=False, torn=None):
    """torn: the state a power loss during this state's flash write leaves, or a list of them
    when the write can tear into several states (each one is a possible outcome)."""
    return {"edges": edges, "cold": cold, "writes": writes, "torn": torn}


# Sector 0 (0xF8000000-0xF8001FFF, 8 KB, recovery_check R9) holds the update marker, the
# bootflag, the RAM-exec flag 0xF8000008 and word 0xF800000C (bootloader_check BL6). Every
# rewrite is erase -> program (R2; the bootloader's own 0x103A50). Board adjustment
# (0xF8002000) is in sector 1. PREDICTED edges below are Canon's bootloader code executed under
# emulation (tools/bootloader_check.py BL3-BL12, image read from this body), not seen on the camera.
#
# Torn, sector 0 does not only read erased (corrected 2026-12-02, tools/dflags_check.py DF3).
# A loss after the erase and during programming leaves the marker armed (SECTOR0_TORN) or a
# decision-equivalent stock/flagged body. A loss inside the erase leaves the words indeterminate
# (NOR erase: preprogram, then erase pulses; the part is unknown); with [0xF8000008] != -1 every
# power-on is sent to RAM execution ahead of update mode, and update mode copies that word.
SECTOR0_TEARS = ["SECTOR0_TORN", "SECTOR0_RAMEXEC", "FLAGGED_OFF", "STOCK"]
SECTOR0_RAMEXEC = S([
    ("power on with an SL repair card: RAM-exec flag != -1 opens the card check, mode 6 runs "
     "AUTOEXEC.BIN (BL3, BL11, DF3)", "RAMEXEC_REPAIR", "PREDICTED"),
    ("power on without one: stage 1 jumps to 0x800000, undefined RAM (BL3, DF3)", "SECTOR0_RAMEXEC",
     "PREDICTED")], cold="SECTOR0_RAMEXEC")
# The repair keeps the bootflag set ({0,-1,-1,-1}): the pre-tear marker is indeterminate, and a
# torn main firmware behind an armed marker must keep the card path (review 2026-12-02, RP4).
# Pristine stock is then the erase-free clear (CLEARING_ERASEFREE) after a card-less stock boot.
RAMEXEC_REPAIR = S([
    ("repair image (payload/recovery/repair_ramexec) rewrites sector 0 to {0,-1,-1,-1} via "
     "FLAG_WRITE 0x103A50 + 16-byte/8KB verify (RP4 emulated, not run on hardware)",
     "FLAGGED_OFF", "PREDICTED")], writes=True, torn=SECTOR0_TEARS)
# Erase-free bootflag clear (payload/recovery/clear_bootflag, RP5): 1 -> 0 halfword unlock-bypass
# programming of [0xF8000004] := 0 with zero sector erases. Every power-loss tear leaves either
# FLAGGED_OFF (no bit cleared yet) or STOCK (any bit cleared -> != -1); never SECTOR0_TORN or
# SECTOR0_RAMEXEC. Still PREDICTED (not run on hardware).
CLEARING_ERASEFREE = S([
    ("clear_bootflag programs [0xF8000004] := 0 via 1->0 unlock-bypass with 0 erases "
     "(RP5 emulated, not run on hardware)",
     "STOCK", "PREDICTED")], writes=True, torn=["FLAGGED_OFF", "STOCK"])


def sector0_torn(autoexec):
    edges = [
        ("power on, card holds only Canon's 1.0.6 FIR: marker armed -> update mode loads it (BL3, BL6)",
         "BL_UPDATE", "PREDICTED"),
        ("power on, no valid FIR: update mode shows screen 1, then the UART menu (BL6)",
         "BL_NOFIR", "PREDICTED")]
    if autoexec:
        edges.insert(0, ("power on, SL card in: flag -1 -> card check -> AUTOEXEC.BIN (BL3, BL11)",
                         "SL_BOOT_TORN", "PREDICTED"))
    return S(edges, cold="SECTOR0_TORN")


# Entering update mode rewrites sector 0 first, unconditionally (BL6).
BL_UPDATE = S([
    ("MPU acks {0x61,2}; 1.0.6 re-flash completes, flag copied (R1, R2)", "FLAGGED_STOCK", "UNKNOWN"),
    ("MPU never acks; untimed wait (R6)", "HUNG_UPDATE", "RE")], writes=True, torn=SECTOR0_TEARS)
BL_NOFIR = S([], cold="SECTOR0_TORN")
FLAGGED_OFF_EDGES = [("power on, no marked card: card check fails, 0xFF810000 (BL3)",
                      "FLAGGED_STOCK", "PREDICTED")]
FLAGGED_STOCK = S([
    ("menu: launch disabler FIR (route A)", "DISABLING", "EXEC"),
    ("menu: re-flash Canon 1.0.6 (flag copied, R2)", "FLAGGED_STOCK", "EXEC")], cold="FLAGGED_OFF")
DISABLING = S([("flasher RMW sets 0xF8000004 := 0 (R2)", "STOCK", "RE")],
              writes=True, torn=SECTOR0_TEARS)
TEAR_STATES = {"SECTOR0_RAMEXEC": SECTOR0_RAMEXEC, "RAMEXEC_REPAIR": RAMEXEC_REPAIR}

# Route A as recorded before the bootloader image: no write on the launch path. Kept as the
# baseline that the battery-pull and flag-write controls act on.
A_BASE = {"normal_boot": False, "states": {
    "STOCK": S([("menu: launch SL FIR (route A)", "SL_SESSION", "EXEC")], cold="STOCK"),
    "SL_SESSION": S([
        ("battery pull", "STOCK", "EXEC"),
        ("power switch: MPU TERMINATE -> COM_CMD_SHUT_DOWN", "STOCK", "PREDICTED"),
        ("intermittent freeze (key-log build)", "HUNG", "EXEC")], cold="STOCK"),
    "HUNG": S([("battery pull", "STOCK", "EXEC")], cold="STOCK"),
}}

CANDIDATES = {
    # Route A: SL is a guest of Canon's update session, launched from the menu each time. The
    # menu's watchdog reset enters bootloader update mode, which rewrites sector 0 before it
    # reads any FIR (BL3, BL6). That window is Canon's own and opens on every menu launch
    # (route B's enabler and route D's launch included); it is modelled here, once.
    "A_menu_session": {"normal_boot": False, "states": {
        "STOCK": S([("menu: launch SL FIR: WDT reset -> bootloader update mode", "BL_ENTRY", "EXEC")],
                   cold="STOCK"),
        "BL_ENTRY": S([("update mode loads the SL FIR", "SL_SESSION", "EXEC")],
                      writes=True, torn=SECTOR0_TEARS),
        **{k: v for k, v in A_BASE["states"].items() if k != "STOCK"},
        "SECTOR0_TORN": sector0_torn(False), "BL_UPDATE": BL_UPDATE, "BL_NOFIR": BL_NOFIR,
        "HUNG_UPDATE": S([], cold="SECTOR0_TORN"),
        # Reached after the RAM-exec repair (flag kept -1); the erase-free clear returns to stock.
        "FLAGGED_OFF": S([
            ("power on with erase-free clear card: mode 6 runs clear_bootflag (BL3, BL11, RP5)",
             "CLEARING_ERASEFREE", "PREDICTED")] + FLAGGED_OFF_EDGES, cold="FLAGGED_OFF"),
        "CLEARING_ERASEFREE": CLEARING_ERASEFREE,
        "FLAGGED_STOCK": FLAGGED_STOCK, "DISABLING": DISABLING, **TEAR_STATES,
    }},
    # Route B: bootflag + bootable card + AUTOEXEC.BIN, on the 30D's own bootloader (BL3, BL4, BL11).
    "B_bootflag_autoexec": {"normal_boot": True, "states": {
        "STOCK": S([("menu: launch enabler FIR (route A)", "ENABLING", "EXEC")], cold="STOCK"),
        "ENABLING": S([("flasher RMW 0x8022A8 sets 0xF8000004 := -1 (R2)", "FLAGGED_OFF", "RE")],
                      writes=True, torn=SECTOR0_TEARS),
        "FLAGGED_OFF": S([
            ("power on with SL card: card check -> mode 6 runs AUTOEXEC.BIN (BL3, BL4, BL11)",
             "SL_BOOT", "PREDICTED"),
            ("power on with erase-free clear card: mode 6 runs clear_bootflag (BL3, BL11, RP5)",
             "CLEARING_ERASEFREE", "PREDICTED")] + FLAGGED_OFF_EDGES, cold="FLAGGED_OFF"),
        "CLEARING_ERASEFREE": CLEARING_ERASEFREE,
        "SL_BOOT": S([
            ("autoload replays Canon's cold start with an SL task; resident while shooting unproven",
             GOAL, "UNKNOWN"),
            ("AUTOEXEC.BIN returns or SL hangs: UART menu / hang (BL11)", "HUNG", "PREDICTED"),
            ("SL hangs", "HUNG", "EXEC")], cold="FLAGGED_OFF"),
        "HUNG": S([("battery pull", "FLAGGED_OFF", "EXEC")], cold="FLAGGED_OFF"),
        GOAL: S([("power off", "FLAGGED_OFF", "UNKNOWN")], cold="FLAGGED_OFF"),
        "FLAGGED_STOCK": FLAGGED_STOCK, "DISABLING": DISABLING,
        "SECTOR0_TORN": sector0_torn(True), "BL_UPDATE": BL_UPDATE, "BL_NOFIR": BL_NOFIR,
        "HUNG_UPDATE": S([], cold="SECTOR0_TORN"),
        # The card path runs before the marker test (BL3), so SL boots with the marker still
        # armed; any later power-on without the card enters update mode, never 0xFF810000.
        "SL_BOOT_TORN": S([("SL hangs or AUTOEXEC.BIN returns (BL11)", "SECTOR0_TORN", "PREDICTED")],
                          cold="SECTOR0_TORN"),
        **TEAR_STATES,
    }},
    # Route C: a modified MAIN_FIRMWARE written by Canon's flasher (persistent hook in the image).
    "C_modified_main": {"normal_boot": True, "states": {
        "STOCK": S([("menu: launch FIR with modified MAIN_FIRMWARE", "WRITING_MAIN", "EXEC")],
                   cold="STOCK"),
        "WRITING_MAIN": S([("flasher completes, clears marker (R1)", "MOD_OFF", "RE")],
                          writes=True, torn="MAIN_TORN"),
        "MAIN_TORN": S([
            ("power on: marker armed -> update mode loads Canon's FIR (R1, BL3, BL6)", "BL_UPDATE",
             "PREDICTED"),
            ("power on, no valid FIR: screen 1, then the UART menu (BL6)", "BL_NOFIR", "PREDICTED")],
            cold="MAIN_TORN"),
        "BL_UPDATE": S([
            ("MPU acks; 1.0.6 re-flash completes", "STOCK", "UNKNOWN"),
            ("MPU never acks; untimed wait (R6)", "HUNG_UPDATE", "RE")], cold="MAIN_TORN"),
        "BL_NOFIR": S([], cold="MAIN_TORN"),
        "HUNG_UPDATE": S([], cold="MAIN_TORN"),
        "MOD_OFF": S([
            ("power on: modified image boots with SL", GOAL, "UNKNOWN"),
            ("power on: modified image does not boot", "MOD_DEAD", "UNKNOWN")], cold="MOD_OFF"),
        # Marker already cleared (R1). The bootloader reads no byte of the main image and has no
        # key trigger: its inputs are the WDT-reset bit, a factory strap and the three flag words
        # (BL3), so a stock-flagged body has no second trigger (B-R5).
        "MOD_DEAD": S([], cold="MOD_DEAD"),
        GOAL: S([("menu: re-flash Canon 1.0.6", "REFLASH", "EXEC")], cold="MOD_OFF"),
        "REFLASH": S([("Canon 1.0.6 update completes", "STOCK", "EXEC")],
                     writes=True, torn="MAIN_TORN"),
    }},
    # Route D: FIR -> warm restart into Canon firmware with an SL task (blocked, R-14).
    "D_warm_restart": {"normal_boot": False, "states": {
        "STOCK": S([("menu: launch SL FIR (route A)", "SL_SESSION", "EXEC")], cold="STOCK"),
        "SL_SESSION": S([
            ("warm restart: menu frozen / black LCD (3 runs)", "FROZEN", "EXEC"),
            ("warm restart reaches shooting with SL resident", GOAL, "UNKNOWN")], cold="STOCK"),
        "FROZEN": S([("battery pull", "STOCK", "EXEC")], cold="STOCK"),
        GOAL: S([], cold="STOCK"),
    }},
}


def graph(states):
    """Edges with injected power loss; raises ValueError if the model is ill-formed."""
    g = {}
    for name, st in states.items():
        out = list(st["edges"])
        if st["writes"]:
            torn = st["torn"] if isinstance(st["torn"], list) else [st["torn"]]
            if not torn or any(t not in states for t in torn):
                raise ValueError(f"{name} writes flash but declares no torn state")
            out += [("power lost during the write" + (f" -> {t}" if len(torn) > 1 else ""), t, "RE")
                    for t in torn]
        elif st["cold"] in states:
            out.append(("power lost / battery pull", st["cold"], "EXEC"))
        for _, t, ev in out:
            if t not in states or ev not in LEVELS:
                raise ValueError(f"{name}: bad edge to {t} ({ev})")
        g[name] = out
    return g


def reach(g, start, ok=lambda ev: True):
    seen, todo = {start}, [start]
    while todo:
        for _, t, ev in g[todo.pop()]:
            if ok(ev) and t not in seen:
                seen.add(t)
                todo.append(t)
    return seen


def cheapest(g, start, goals):
    """Path to a goal that leans least on unverified edges: list of those edges, or None."""
    heap, best = [(0, 0, start, [])], {}
    n = 0
    while heap:
        cost, _, s, path = heapq.heappop(heap)
        if s in goals:
            return path
        if best.get(s, 1 << 30) <= cost:
            continue
        best[s] = cost
        for label, t, ev in g[s]:
            n += 1
            step = [] if ev in TRUSTED else [(s, label, ev)]
            heapq.heappush(heap, (cost + LEVELS[ev], n, t, path + step))
    return None


def verdict(cand):
    g = graph(cand["states"])
    states = reach(g, "STOCK")
    trusted = lambda ev: ev in TRUSTED
    stuck_shoot = sorted(s for s in states if not reach(g, s, trusted) & SHOOT)
    stuck_pristine = sorted(s for s in states if not reach(g, s, trusted) & PRISTINE)
    needed = {}
    for s in stuck_shoot:
        p = cheapest(g, s, SHOOT)
        needed[s] = p if p is not None else "no path at any evidence level"
    return {"reachable": sorted(states),
            "recoverable": not stuck_shoot and not stuck_pristine,
            "stuck_shoot": stuck_shoot, "stuck_pristine": stuck_pristine,
            "goal_supported": GOAL in reach(g, "STOCK", trusted),
            "goal_possible": GOAL in states,
            "needed": needed}


def supported(cand, v):
    return cand["normal_boot"] and v["recoverable"] and v["goal_supported"]


def assume(cand):
    """'Recovery works': every unverified edge becomes EXEC and unknown brick outcomes vanish."""
    c = copy.deepcopy(cand)
    for st in c["states"].values():
        st["edges"] = [(l, t, "EXEC") for l, t, ev in st["edges"]
                       if not (ev == "UNKNOWN" and t in BRICK)]
    return c


def report(name, cand, v):
    print(f"{name}: normal boot={cand['normal_boot']} recoverable(EXEC only)={v['recoverable']} "
          f"goal reachable={v['goal_possible']} goal on EXEC={v['goal_supported']} "
          f"supported={supported(cand, v)}")
    for s in v["stuck_shoot"]:
        need = v["needed"][s]
        if isinstance(need, str):
            print(f"    {s}: {need}")
        else:
            print(f"    {s}: needs " + "; ".join(f"[{ev}] {lab}" for _, lab, ev in need))
    extra = [s for s in v["stuck_pristine"] if s not in v["stuck_shoot"]]
    if extra:
        print(f"    no EXEC path back to unmodified flash from: {', '.join(extra)}")


def main():
    fails, V = [], {}
    for name, cand in CANDIDATES.items():
        V[name] = verdict(cand)
        report(name, cand, V[name])
    need = lambda ok, what: ok or fails.append(what)

    a, b, c, d = (V[k] for k in CANDIDATES)
    ga, base = graph(CANDIDATES["A_menu_session"]["states"]), verdict(A_BASE)
    need(base["recoverable"] and not base["goal_possible"],
         "A outside the launch window: recoverable on EXEC, not a resident mode")
    torn_reach = reach(ga, "SECTOR0_TORN") | reach(ga, "SECTOR0_RAMEXEC")
    need(not a["recoverable"] and {"SECTOR0_TORN", "SECTOR0_RAMEXEC"} <= set(a["stuck_shoot"])
         and set(a["stuck_shoot"]) <= torn_reach and not set(a["reachable"]) & BRICK,
         "A: only the bootloader's launch rewrite of sector 0 leaves EXEC recovery, and it is no brick")
    ram = a["needed"].get("SECTOR0_RAMEXEC")
    repair = CANDIDATES["A_menu_session"]["states"]["RAMEXEC_REPAIR"]["edges"]
    need(isinstance(ram, list) and any(t == "RAMEXEC_REPAIR" for t in (
            u for _, u, _ in ga["SECTOR0_RAMEXEC"]))
         and {u for _, u, _ in ga["SECTOR0_RAMEXEC"]} <= {"SECTOR0_RAMEXEC", "RAMEXEC_REPAIR"}
         and repair and all(ev == "PREDICTED" for _, _, ev in repair)
         and any(s == "SECTOR0_RAMEXEC" and "repair card" in lab for s, lab, _ in ram),
         "A: a tear inside the erase can leave the RAM-exec flag set; Canon's update mode is never "
         "reached from it, and its only exit is the built SL repair image (PREDICTED via RP4, not EXEC)")
    def repair_keeps_card_path(cand):
        g = graph(cand["states"])
        exits = {t for lab, t, _ in g["RAMEXEC_REPAIR"] if "power lost" not in lab}
        return exits == {"FLAGGED_OFF"} and "CLEARING_ERASEFREE" in reach(g, "RAMEXEC_REPAIR")
    need(all(repair_keeps_card_path(CANDIDATES[k]) for k in ("A_menu_session", "B_bootflag_autoexec")),
         "A/B: the RAM-exec repair keeps the bootflag (card path open, RP4); stock follows via the "
         "erase-free clear")
    gb = graph(CANDIDATES["B_bootflag_autoexec"]["states"])
    ef_torn = {t for lab, t, _ in gb["CLEARING_ERASEFREE"] if "power lost" in lab}
    need(ef_torn == {"FLAGGED_OFF", "STOCK"}
         and not (ef_torn & {"SECTOR0_TORN", "SECTOR0_RAMEXEC"})
         and "CLEARING_ERASEFREE" in b["stuck_pristine"],
         "B: erase-free bootflag clear tears only to FLAGGED_OFF/STOCK (0 erase window), still not EXEC")
    need(not b["recoverable"] and {"SECTOR0_TORN", "SECTOR0_RAMEXEC"} <= set(b["stuck_shoot"]),
         "B: torn sector 0 has no EXEC exit")
    need(not set(b["reachable"]) & BRICK, "B: no brick state once the bootloader is known (BL3)")
    need(isinstance(b["needed"].get("FLAGGED_OFF"), list) and b["needed"]["FLAGGED_OFF"]
         and all(ev == "PREDICTED" for _, _, ev in b["needed"]["FLAGGED_OFF"]),
         "B: the card-removal fallback needs only PREDICTED (bootloader-emulated) evidence")
    need(not c["recoverable"] and c["needed"].get("MOD_DEAD") == "no path at any evidence level",
         "C: installed-but-unbootable image has no exit at all (B-R5)")
    need(d["recoverable"] and not d["goal_supported"], "D: recoverable, goal only UNKNOWN")
    need(not any(supported(CANDIDATES[k], V[k]) for k in CANDIDATES),
         "no supported normal-boot architecture today")
    print("positive:", "PASS" if not fails else f"FAIL {fails}")

    A = A_BASE
    no_pull = copy.deepcopy(A)
    for st in no_pull["states"].values():
        st["edges"] = [e for e in st["edges"] if e[0] != "battery pull"]
        st["cold"] = None
    with_flag = copy.deepcopy(A)
    with_flag["states"]["STOCK"] = S([("menu: launch SL FIR that also sets the flag", "ENABLING", "EXEC")],
                                     cold="STOCK")
    with_flag["states"]["ENABLING"] = S([("flasher RMW sets the flag", "SL_SESSION", "RE")],
                                        writes=True, torn="SECTOR0_TORN")
    for k in ("SECTOR0_TORN", "BL_UPDATE", "BL_NOFIR", "HUNG_UPDATE", "SL_BOOT", "SL_BOOT_TORN", "FLAGGED_STOCK",
              "FLAGGED_OFF", "DISABLING", "CLEARING_ERASEFREE", GOAL, "SECTOR0_RAMEXEC", "RAMEXEC_REPAIR"):
        with_flag["states"][k] = copy.deepcopy(CANDIDATES["B_bootflag_autoexec"]["states"][k])
    with_flag["states"]["SL_SESSION"]["cold"] = "FLAGGED_OFF"
    graph(with_flag["states"])          # must be well formed, so its rejection is a verdict
    untorn = copy.deepcopy(CANDIDATES["B_bootflag_autoexec"])
    untorn["states"]["ENABLING"]["torn"] = None
    second_trigger = copy.deepcopy(CANDIDATES["C_modified_main"])
    second_trigger["states"]["MOD_DEAD"]["edges"] = [
        ("hypothetical key-combo update mode", "BL_UPDATE", "UNKNOWN")]

    def rejected_A(cand):
        try:
            return not verdict(cand)["recoverable"]
        except ValueError:
            return True

    sibling = copy.deepcopy(CANDIDATES["B_bootflag_autoexec"])
    sibling["states"]["FLAGGED_OFF"]["edges"] = [
        (l, t, "SIBLING" if t == "FLAGGED_STOCK" else ev)
        for l, t, ev in sibling["states"]["FLAGGED_OFF"]["edges"]]
    no_launch_write = copy.deepcopy(CANDIDATES["A_menu_session"])
    no_launch_write["states"]["BL_ENTRY"]["writes"] = False
    no_launch_write["states"]["BL_ENTRY"]["cold"] = "STOCK"
    erased_only = copy.deepcopy(CANDIDATES["A_menu_session"])     # the 543d1a1 tear model
    for st in erased_only["states"].values():
        if st["writes"]:
            st["torn"] = "SECTOR0_TORN" if st["torn"] == SECTOR0_TEARS else st["torn"]
    no_repair = copy.deepcopy(CANDIDATES["A_menu_session"])
    no_repair["states"]["SECTOR0_RAMEXEC"]["edges"] = [
        e for e in no_repair["states"]["SECTOR0_RAMEXEC"]["edges"] if e[1] != "RAMEXEC_REPAIR"]
    erasing_clear = copy.deepcopy(CANDIDATES["B_bootflag_autoexec"])
    erasing_clear["states"]["CLEARING_ERASEFREE"]["torn"] = SECTOR0_TEARS
    ef_with_erase = {t for lab, t, _ in graph(erasing_clear["states"])["CLEARING_ERASEFREE"]
                     if "power lost" in lab}
    stock_repair = copy.deepcopy(CANDIDATES["A_menu_session"])     # the 96176b6 repair target
    stock_repair["states"]["RAMEXEC_REPAIR"]["edges"] = [
        (l, "STOCK", ev) for l, _, ev in stock_repair["states"]["RAMEXEC_REPAIR"]["edges"]]

    controls = {  # each must flip the verdict it targets
        "A without battery pull is rejected": rejected_A(no_pull),
        "A without the launch rewrite is recoverable again": verdict(no_launch_write)["recoverable"],
        "B's fallback back on sibling evidence fails the PREDICTED-only check": any(
            ev == "SIBLING" for _, _, ev in verdict(sibling)["needed"]["FLAGGED_OFF"]),
        "A that writes the bootflag is rejected": rejected_A(with_flag),
        "a flash write without a torn state is rejected": rejected_A(untorn),
        "B accepted once recovery is assumed to work": supported(
            assume(CANDIDATES["B_bootflag_autoexec"]), verdict(assume(CANDIDATES["B_bootflag_autoexec"]))),
        "C's dead end is found as a path once a second trigger is declared": isinstance(
            verdict(second_trigger)["needed"]["MOD_DEAD"], list),
        "the erased-only tear model (543d1a1) never reaches the RAM-exec state": "SECTOR0_RAMEXEC" not in
            verdict(erased_only)["reachable"],
        "without the card-path repair the RAM-exec tear is a dead end": verdict(no_repair)["needed"].get(
            "SECTOR0_RAMEXEC") == "no path at any evidence level",
        "re-introducing sector erase to clear_bootflag re-opens RAM_EXEC/SECTOR0_TORN tears": bool(
            ef_with_erase & {"SECTOR0_TORN", "SECTOR0_RAMEXEC"}),
        "a repair straight to {0,0,-1,-1} fails the card-path check": not repair_keeps_card_path(
            stock_repair),
    }
    bad = 0
    for k, ok in controls.items():
        bad += not ok
        print(f"control [{k}]:", "ok" if ok else "FAILED")
    sys.exit(1 if fails or bad else 0)


if __name__ == "__main__":
    main()
