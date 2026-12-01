#!/usr/bin/env python3
"""fir_release.py -- offline FIR release pipeline for Silver Lantern v0.1.0-alpha.

Builds and verifies, without a camera and without touching a card, what a Silver Lantern
FIR release would consist of:

  1. stock container   the operator's Canon 1.0.6 FIR must decrypt, re-encrypt and
                      re-checksum byte-exactly, and pass Canon's own FIR check;
  2. compatibility     the FIR load base is re-derived from the stock flasher's own cstart,
                      the payload link base and execution base are reconciled, the runtime
                      identity fingerprint is matched against the MAIN_FIRMWARE item, and
                      the candidate version passes the update version gate;
  3. container build   the reference custom-code payload is built with the existing
                      payload/build.sh and packed with tools/fir_build.py, twice;
  4. ARM executable    the integrated runtime ARM build (runtime `make arm`) is built twice,
                      with its stack and libc gates, and its target attributes are checked;
  5. artifact integrity  the built container is decrypted again, its payload region compared
                      byte-for-byte, its checksum recomputed, and tools/transition_audit.py
                      must find no new boot-handover, flash-store or intercom violation;
  6. reproducibility   the container and the ARM artifacts must be byte-identical across two
                      clean builds;
  7. loading gate      the artifact is deployable only if its own loading route is an
                      evidenced normal-operation route (release/fir/<release>/
                      LOADING_EVIDENCE.json) and the container carries the alpha payload.
                      A menu-launched/updater-session FIR can never satisfy this.

Usage (run from the repository root, WSL/Linux per AGENTS.md):

  python3 tools/fir_release.py \
      --official-fir artifacts/recovered_scratchpad/fw_dl/fir/30d00106.fir \
      --official-dec artifacts/recovery/30d106.dec

  python3 tools/fir_release.py --gate-only    # re-evaluate the committed gate; no Canon files

Inputs are the operator's own Canon files and are never written to the repository
(.gitignore excludes *.FIR, *.fir, *.dec and artifacts/). Exit status: 0 = deployable
artifact published, 2 = all checks passed but the release is withheld by the loading gate,
1 = a check failed. No camera, card, flash or NVRAM is touched at any point.
GPLv2. Part of Silver Lantern.
"""
from __future__ import annotations

import argparse
import datetime
import hashlib
import json
import os
import platform
import re
import shutil
import struct
import subprocess
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
TOOLS = REPO / "tools"
sys.path.insert(0, str(TOOLS))

import cfw_fir                                            # noqa: E402  (stock pins, checksum, emulated FIR check)
import fir_build                                          # noqa: E402  (container assembly)
import transition_audit                                   # noqa: E402  (session/boot/flash/intercom rules)

LOAD = cfw_fir.LOAD                                       # 0x800000: whole FIR file load base [RE]
KS_PERIOD = cfw_fir.KS_PERIOD                             # fw2 XOR tables: 512 x 513
FIR_OFFSET = 0x30                                         # container header size [RE]
RUN_OFFSET = 0x30                                         # payload = flasher slot: load_base + 0x30 [RE]
MODEL_ID = 0x80000234
STOCK_ITEMS = ["BIND_RESOURCE", "MAIN_FIRMWARE", "ModelName", "ModelID", "FirmwareVersion",
               "ICUVersion", "FileSizeTable", "LensNameTbl", "AdjWbFix", "CrwParam",
               "FlavorLutParam", "ColorAdjustDefaultAngel"]

# The only payload build_payload() can put in a container (payload/build.sh, payload/src).
BUILT_CONTAINER_PAYLOAD = "reference-diag"
BUILT_FORM = "fir-updater"

# Minimum acceptance criteria for a camera alpha, per normal-operation entry
# (docs/RELEASE_READINESS_LEDGER.md §3). Fixed here so the evidence file cannot drop a
# criterion or mark it optional: each must be present and carry EXEC.
ALPHA_CRITERIA = {
    "bootflag-autoload": (
        "bootloader_marker_semantics", "card_marker_check", "mpu_ack_in_bootloader_update",
        "alpha_payload_startup", "resident_while_shooting", "stock_shooting_preserved",
        "recovery_card_removal_fallback", "recovery_disable_bootdisk_observed",
        "flash_backup_sector0",
    ),
}


class CheckError(RuntimeError):
    """A release check failed. The message names the check and what was expected."""


def must(cond, msg):
    if not cond:
        raise CheckError(msg)


def sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def u32(b, off):
    return struct.unpack_from("<I", b, off)[0]


def run(cmd, cwd=REPO, env=None, timeout=900):
    proc = subprocess.run([str(c) for c in cmd], cwd=str(cwd), env=env, text=True,
                          stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=timeout)
    if proc.returncode != 0:
        raise CheckError("command failed (%d): %s\n%s" % (proc.returncode, " ".join(map(str, cmd)),
                                                          proc.stdout[-4000:]))
    return proc.stdout


def version_tuple(text: str):
    return tuple(int(p) for p in text.split("."))


def git(*args) -> str:
    """Git metadata for the records. Falls back to the native Windows git under WSL."""
    last = None
    for exe in ("git", "git.exe"):
        try:
            return run([exe, *args], timeout=120).strip()
        except (CheckError, OSError) as exc:
            last = exc
    raise CheckError("git metadata unavailable (%s); pass --source-date-epoch" % last)


def git_or_undetermined(*args) -> str:
    try:
        return git(*args)
    except CheckError:
        return "undetermined"


LS_LINE = re.compile(r"^-[rwx-]{9}\s")          # `ls -l` output carries a wall-clock mtime


def sanitize_log(text: str) -> str:
    """Keep build logs reproducible: drop the only wall-clock output (`ls -l`) and the
    checkout path that make prints on entering a directory."""
    return "\n".join(line.replace(str(REPO), "<repo>") for line in text.splitlines()
                     if not LS_LINE.match(line)) + "\n"


def parse_version(img, off=0x10):
    raw = bytes(img[off:off + 16]).split(b"\0")[0]
    return raw.decode("ascii", "replace")


# ----------------------------------------------------------------- stock container (stage 1)
def stock_checks(enc: bytes, dec: bytes, k1: bytes, k2: bytes) -> dict:
    """Prove the stock container is the pinned 1.0.6 FIR and that our crypto model matches."""
    img, ks = cfw_fir.load(enc, dec)          # hash pins, ModelID, checksum, keystream period

    must(u32(dec, 0) == MODEL_ID, "stock ModelID is not 0x80000234")
    must(u32(dec, 0x20) == cfw_fir.fsum(dec), "stock header checksum does not recompute")
    must(u32(dec, 0x24) == FIR_OFFSET, "stock header size field is not 0x30")
    version = parse_version(dec)
    must(version == "1.0.6", "stock version is %r, expected 1.0.6" % version)

    data_off = u32(dec, 0x28)
    must(FIR_OFFSET < data_off < len(dec), "stock data offset 0x%X is not inside the file" % data_off)
    must((data_off - FIR_OFFSET) % 4 == 0, "stock flasher extent is not word-aligned")

    # Round trip through the published fw2 tables, not only through the derived keystream.
    ks2 = bytes(k1[i % len(k1)] ^ k2[i % len(k2)] for i in range(KS_PERIOD))
    must(ks2 == ks, "derived keystream differs from the fw2 key tables (k1/k2 do not match)")
    csum_ok, identical = fir_build.roundtrip_ok(enc, k1, k2)
    must(csum_ok, "stock checksum does not verify through fir_build.roundtrip_ok")
    must(identical, "stock decrypt/re-encrypt is not byte-identical")

    # Canon's own FIR check must accept the stock image, and must reject a corrupted copy.
    must(cfw_fir.emulate_check(dec) & 1 == 0, "Canon's own FIR check rejects the stock image")
    corrupt = bytearray(dec)
    corrupt[data_off + 0x200] ^= 0xFF
    must(cfw_fir.emulate_check(bytes(corrupt)) & 1 == 1,
         "control failed: Canon's FIR check accepted a corrupted stock image")

    return {"model_id": "0x%08X" % u32(dec, 0), "version": version, "sha256": sha256_bytes(enc),
            "decrypted_sha256": sha256_bytes(dec), "size_bytes": len(enc), "data_offset": data_off,
            "flasher_bytes": data_off - FIR_OFFSET, "keystream_period": len(ks),
            "checksum_ok": True, "roundtrip_identical": True, "canon_own_check": "accept",
            "control_corrupt_rejected": True}


def parse_directory(dec: bytes) -> dict:
    data_off = u32(dec, 0x28)
    crc, items, struct_sz, hdr_dir, dir_sz, data_sz = struct.unpack_from("<6I", dec, data_off)
    stride = 0x28                                   # item record: type, offset, size, name[0x1C]
    must(struct_sz == 0x18, "data header size is 0x%X, expected 0x18" % struct_sz)
    must(dir_sz == items * stride, "directory size does not match the item count")
    must(hdr_dir == struct_sz + dir_sz, "header + directory size is inconsistent")
    must(data_off + hdr_dir <= len(dec), "data directory runs past the file end")
    listed = []
    for i in range(items):
        base = data_off + struct_sz + i * stride
        typ, off, size = struct.unpack_from("<3I", dec, base)
        name = bytes(dec[base + 12:base + stride]).split(b"\0")[0].decode("ascii", "replace")
        must(off >= hdr_dir, "item %d starts inside the directory" % i)
        must(data_off + off + size <= len(dec), "item %d runs past the file end" % i)
        listed.append({"index": i, "type": typ, "offset": off, "size": size, "name": name})
    must([it["name"] for it in listed] == STOCK_ITEMS, "FIR item directory differs from 1.0.6")
    must(max(it["offset"] + it["size"] for it in listed) == hdr_dir + data_sz,
         "item extents do not add up to the declared data size")
    must(data_off + hdr_dir + data_sz == len(dec), "data directory does not end at the file end")
    must(listed[1]["type"] == 3, "MAIN_FIRMWARE is not a type-3 item")
    return {"data_crc": "0x%08X" % crc, "items": listed, "data_offset": data_off,
            "data_size": data_sz}


def item_bytes(dec: bytes, items: list, name: str) -> bytes:
    it = next(i for i in items if i["name"] == name)
    data_off = u32(dec, 0x28)
    return bytes(dec[data_off + it["offset"]:data_off + it["offset"] + it["size"]])


def derive_load_base(dec: bytes) -> dict:
    """Re-derive the FIR load base from the stock flasher's own cstart (HARDWARE_MAP.md §3)."""
    w = lambda addr: u32(dec, addr)          # file offset == run address - LOAD
    must(w(0x30) == 0xE3A00002, "flasher entry is not `mov r0,#2` at 0x%X" % (LOAD + 0x30))
    must(w(0xA4) == 0xE51FF004, "cstart has no `ldr pc,[pc,#-4]`")
    lit = w(0xA8)
    must(lit & 0xFF000000 == LOAD & 0xFF000000, "cstart jump literal 0x%08X is outside RAM" % lit)
    load_base = lit - 0xBC
    must(load_base == LOAD, "derived load base 0x%X differs from the documented 0x%X"
         % (load_base, LOAD))
    must(w(0xAC) == 0x1900, "cstart stack literal is not 0x1900")
    return {"load_base": "0x%08X" % load_base, "flasher_entry": "0x%08X" % (load_base + 0x30),
            "payload_run_base": "0x%08X" % (load_base + RUN_OFFSET),
            "evidence": "flasher cstart at file 0x54: SP=0x1900, ldr pc,=0x%08X" % lit}


def identity_fingerprint(dec: bytes, items: list) -> dict:
    """Match the runtime identity gate (payload/src/stubs_30d_106.h) against MAIN_FIRMWARE."""
    header = (REPO / "payload" / "src" / "stubs_30d_106.h").read_text(encoding="utf-8")
    rom_base = int(re.search(r"#define\s+SL_ROM_BASE\s+(0x[0-9A-Fa-f]+)u", header).group(1), 16)
    model = int(re.search(r"#define\s+SL_MODELID_30D\s+(0x[0-9A-Fa-f]+)u", header).group(1), 16)
    pairs = []
    for i in range(8):
        a = re.search(r"#define\s+SL_FP_ADDR%d\s+(0x[0-9A-Fa-f]+)u" % i, header)
        v = re.search(r"#define\s+SL_FP_WORD%d\s+(0x[0-9A-Fa-f]+)u" % i, header)
        if a and v:
            pairs.append((int(a.group(1), 16), int(v.group(1), 16)))
    must(len(pairs) >= 3, "identity gate in stubs_30d_106.h has fewer than 3 fingerprint points")
    must(model == u32(dec, 0), "identity gate ModelID differs from the FIR header")

    rom = item_bytes(dec, items, "MAIN_FIRMWARE")
    matches = lambda image: all(u32(image, addr - rom_base) == word for addr, word in pairs)
    for addr, word in pairs:
        must(u32(rom, addr - rom_base) == word,
             "fingerprint 0x%08X is 0x%08X, gate expects 0x%08X"
             % (addr, u32(rom, addr - rom_base), word))
    bad = bytearray(rom)
    struct.pack_into("<I", bad, pairs[0][0] - rom_base, pairs[0][1] ^ 1)
    must(matches(rom), "fingerprint predicate rejects the stock image")
    must(not matches(bad), "control failed: a one-word change did not break the fingerprint")
    return {"rom_base": "0x%08X" % rom_base, "main_firmware_sha256": sha256_bytes(rom),
            "points": ["0x%08X=0x%08X" % p for p in pairs], "control_one_word_change": "rejected"}


def version_gate(candidate: str, installed: str) -> dict:
    must(version_tuple(candidate) > version_tuple(installed),
         "candidate version %s is not greater than installed %s: the camera would not offer it"
         % (candidate, installed))
    return {"candidate": candidate, "installed": installed, "accepted": True}


# ----------------------------------------------------------------- container build (stage 3)
def build_payload(outdir: Path) -> dict:
    """Build payload/src with the existing payload/build.sh; pack with tools/fir_build.py."""
    outdir.mkdir(parents=True, exist_ok=True)
    env = os.environ.copy()
    env.update({"OUT": str(outdir), "CROSS": env.get("CROSS", "arm-none-eabi-")})
    env.pop("OFFICIAL_DEC", None)          # build the payload only; packing happens below
    env.pop("K1", None)
    env.pop("K2", None)
    log = run(["bash", "payload/build.sh"], env=env)
    log = sanitize_log(log)
    (outdir / "build.log").write_text(log, encoding="utf-8")
    blob = (outdir / "sl_diag.bin").read_bytes()
    must(len(blob) > 0 and len(blob) % 4 == 0, "payload blob is empty or not word-aligned")
    return {"blob": blob, "log": log, "blob_sha256": sha256_bytes(blob),
            "elf_sha256": sha256_file(outdir / "sl_diag.elf")}


def elf_load_base(elf: Path) -> int:
    text = run(["arm-none-eabi-readelf", "-l", str(elf)])
    loads = [int(m, 16) for m in re.findall(r"LOAD\s+0x[0-9a-f]+\s+0x([0-9a-f]+)", text)]
    must(loads, "no LOAD segment in %s" % elf.name)
    must(len(set(loads)) == 1, "payload has several LOAD bases: %s" % loads)
    return loads[0]


def pack(dec: bytes, blob: bytes, k1: bytes, k2: bytes, version: str):
    enc, data_off = fir_build.build(dec, blob, k1, k2, version.encode())
    must(data_off == FIR_OFFSET + len(blob), "packer data offset 0x%X is not 0x30 + payload"
         % data_off)
    return enc


def decrypt_ks(data: bytes, ks: bytes) -> bytearray:
    out = bytearray(data)
    for n in range(0x20, len(out)):
        out[n] ^= ks[(n - 0x20) % len(ks)]
    return out


def encrypt_ks(data: bytes, ks: bytes) -> bytes:
    return bytes(decrypt_ks(data, ks))


def verify_container(fir: bytes, canon: bytes, blob: bytes, ks: bytes, stock: dict,
                     run_base: int, rom: bytes) -> dict:
    """Every offline check a built container must pass before it may be called an artifact."""
    img = decrypt_ks(fir, ks)
    must(u32(img, 0) == MODEL_ID, "container ModelID is not 0x80000234")
    must(u32(img, 0x20) == cfw_fir.fsum(img), "container checksum does not recompute")
    must(u32(img, 0x24) == FIR_OFFSET, "container header size field changed")
    must(img[0x24:0x28] == canon[0x24:0x28], "container header bytes 0x24..0x28 changed")
    must(u32(img, 0x28) == FIR_OFFSET + len(blob), "container data offset does not follow the payload")
    must(img[FIR_OFFSET:] == blob, "container payload region is not the built payload")
    must(version_tuple(parse_version(img)) > version_tuple(stock["version"]),
         "container version %s does not pass the update version gate (installed %s)"
         % (parse_version(img), stock["version"]))
    must(len(fir) <= stock["flasher_bytes"] + FIR_OFFSET,
         "container is larger than the region the stock flasher occupies")
    must(encrypt_ks(img, ks) == fir, "container decrypt/re-encrypt is not byte-identical")

    # The payload is linked at the FIR load base but runs in the flasher slot (load_base+0x30).
    # That is only safe if the image holds no address of itself: check, then prove behaviour.
    selfrefs = [u32(blob, o) for o in range(0, len(blob) - 3, 4)
                if LOAD <= u32(blob, o) < LOAD + len(blob)
                or run_base <= u32(blob, o) < run_base + len(blob)]
    must(not selfrefs, "payload holds image-absolute literals: %s"
         % ", ".join("0x%08X" % v for v in selfrefs[:4]))

    kind, fails, note = transition_audit.audit(fir, canon, ks, rom)
    must(kind == "replacement", "container is not a replacement build: %s" % kind)
    must(set(fails) == {"S"},
         "container violates %s; expected only S (replaces Canon's flasher by design)"
         % (", ".join(sorted(fails)) or "nothing"))
    payload = bytes(img[FIR_OFFSET:u32(img, 0x28)])
    st = transition_audit.emulate(payload, rom)
    must(not st["flash_writes"], "payload stores into flash space at %s"
         % ["0x%X" % a for a, _ in st["flash_writes"][:4]])
    must(st["entry"] is None, "payload enters Canon's boot path at 0x%X" % (st["entry"] or 0))
    return {"model_id": "0x%08X" % u32(img, 0), "version": parse_version(img),
            "size_bytes": len(fir), "sha256": sha256_bytes(fir),
            "data_offset": "0x%X" % u32(img, 0x28), "payload_bytes": len(blob),
            "payload_embedded_exact": True,
            "roundtrip_identical": True, "position_independent": True,
            "transition_audit": {"kind": kind, "fails": sorted(fails), "note": note},
            "emulation": {"steps": st["steps"], "flash_writes": len(st["flash_writes"]),
                          "boot_entry": st["entry"], "error": st["error"]}}


def audit_selfcheck(canon: bytes, ks: bytes, rom: bytes) -> dict:
    """The container audit must itself be live: its facts, controls and fixtures must pass."""
    canon_flasher = canon[FIR_OFFSET:]
    facts = transition_audit.facts(rom, canon_flasher)
    must(all(ok for _, ok, _ in facts), "transition-audit fact failed: %s"
         % [i for i, ok, _ in facts if not ok])
    controls = transition_audit.fact_controls(rom, canon_flasher)
    must(all(ok for _, ok, _ in controls), "a transition-audit fact control was missed")
    synth = []
    for name, fir, kind, want in transition_audit.synthetic(bytearray(canon), ks):
        got_kind, fails, _ = transition_audit.audit(fir, canon, ks, rom)
        ok = got_kind == kind and "".join(sorted(fails)) == "".join(sorted(want))
        must(ok, "transition-audit control %r returned %s/%s, expected %s/%s"
             % (name, got_kind, sorted(fails), kind, want or "-"))
        synth.append(name)
    return {"facts": len(facts), "fact_controls": len(controls), "audit_controls": len(synth)}


# ----------------------------------------------------------------- ARM executable (stage 4)
# The runtime library and adapter come from `make -C runtime arm` (stack and libc gates); the
# executable is the one integrated alpha, arm_alpha/ (docs/EMBEDDED_ARCHITECTURE.md).
ARM_ARTIFACTS = ("libslruntime.a", "sl_30d.o", "sl_alpha.elf")


def arm_paths() -> dict:
    arm = REPO / "runtime" / "build" / "arm"
    return {"libslruntime.a": arm / "libslruntime.a", "sl_30d.o": arm / "sl_30d.o",
            "sl_alpha.elf": REPO / "arm_alpha" / "build" / "sl_alpha.elf"}


def arm_build() -> dict:
    run(["make", "-C", "runtime", "clean"])
    run(["make", "-C", "arm_alpha", "clean"])
    log = sanitize_log(run(["make", "-C", "runtime", "arm"]) + run(["make", "-C", "arm_alpha", "arm"]))
    paths = arm_paths()
    for p in paths.values():
        must(p.is_file(), "ARM build did not produce %s" % p)
    lib, adapter, elf = paths["libslruntime.a"], paths["sl_30d.o"], paths["sl_alpha.elf"]

    attrs = run(["arm-none-eabi-readelf", "-A", str(adapter)])
    must("Tag_CPU_arch: v5TE" in attrs, "ARM object is not built for ARMv5TE")
    hdr = run(["arm-none-eabi-readelf", "-h", str(elf)])
    must("Machine:" in hdr and "ARM" in hdr, "sl_alpha.elf is not an ARM executable")
    must("soft-float ABI" in hdr, "sl_alpha.elf is not soft-float ABI")
    size = run(["arm-none-eabi-size", str(lib), str(elf)])

    out = {"log": log, "target": "armv5te, soft-float, Version5 EABI",
           "size": size.strip().splitlines()[-2:],
           "gates": "stack and libc gates passed (make -C runtime arm); integrated alpha built "
                    "(make -C arm_alpha arm)"}
    out.update({name: sha256_file(p) for name, p in paths.items()})
    return out


# ----------------------------------------------------------------- loading gate (stage 7)
def load_records(release_dir: Path) -> tuple:
    request = json.loads((release_dir / "RELEASE.json").read_text(encoding="utf-8"))
    evidence = json.loads((release_dir / "LOADING_EVIDENCE.json").read_text(encoding="utf-8"))
    return request, evidence


def route_requirements(route: dict) -> tuple:
    """(required prerequisites, ids lacking EXEC). The entry's alpha criteria are always
    required, and a criterion absent from the route counts as missing."""
    floor = ALPHA_CRITERIA.get(route["entry"], ())
    required = [p for p in route["prerequisites"] if p["required"] or p["id"] in floor]
    listed = {p["id"] for p in route["prerequisites"]}
    return required, ([p["id"] for p in required if p["evidence"] != "EXEC"]
                      + [c for c in floor if c not in listed])


def check_request_matches_build(request: dict) -> None:
    """The request may not declare a payload or form this pipeline does not build."""
    must(request["fir"]["container_payload"] == BUILT_CONTAINER_PAYLOAD,
         "release request declares container payload %r, but this pipeline only builds %r"
         % (request["fir"]["container_payload"], BUILT_CONTAINER_PAYLOAD))
    must(request["artifact"]["form"] == BUILT_FORM,
         "release request declares form %r, but this pipeline only builds %r"
         % (request["artifact"]["form"], BUILT_FORM))


def evaluate_gate(request: dict, evidence: dict) -> dict:
    """Strict, structural gate. Only a normal-operation entry with EXEC evidence can pass."""
    routes = {r["id"]: r for r in evidence["routes"]}
    wanted = request["artifact"]["loading_route"]
    route = routes[wanted]
    normal_entry = evidence["normal_operation_entry"]
    required_form = request["required_forms"].get(route["entry"])

    required, missing = route_requirements(route)
    unsourced = [p["id"] for p in required if not (REPO / p.get("source", "")).is_file()]
    form_ok = required_form == route["form"]
    route_supported = (route["entry"] == normal_entry and route["starts_at_normal_boot"]
                       and not missing and not unsourced and form_ok)

    payload_ok = request["fir"]["container_payload"] == request["alpha_payload"]
    blockers = []
    if not route_supported:
        blockers.append({
            "kind": "loading-architecture",
            "route": route["id"],
            "entry": route["entry"],
            "reason": "route %s is not an evidenced normal-operation architecture" % route["id"],
            "missing_evidence": missing,
            "missing_sources": unsourced,
            "form_matches_entry": form_ok,
        })
    if not payload_ok:
        blockers.append({
            "kind": "payload",
            "reason": "the container carries %r, not the alpha payload %r; a diagnostic or "
                      "menu-only FIR is not the alpha and is not a substitute for it"
                      % (request["fir"]["container_payload"], request["alpha_payload"]),
        })
    deployable = route_supported and payload_ok

    return {
        "schema": "silver-lantern.fir-release-gate.v1",
        "product": request["product"],
        "release": request["release"],
        "artifact": {"form": request["artifact"]["form"], "loading_route": route["id"],
                     "entry": route["entry"], "container_payload": request["fir"]["container_payload"]},
        "required_architecture": normal_entry,
        "verdict": "DEPLOYABLE" if deployable else "WITHHELD",
        "deployable": deployable,
        "route_supported": route_supported,
        "payload_is_alpha": payload_ok,
        "routes": [{
            "id": r["id"], "name": r["name"], "entry": r["entry"],
            "starts_at_normal_boot": r["starts_at_normal_boot"],
            "supported": r["id"] == route["id"] and route_supported,
            "missing_evidence": route_requirements(r)[1],
        } for r in evidence["routes"]],
        "blocking_reasons": blockers,
        "not_a_substitute": "A FIR launched from the Firmware-update menu, and any menu or "
                            "diagnostic payload shown through it, is not normal operation and "
                            "never becomes the alpha by being packaged.",
    }


def _mutate(evidence: dict, route_id: str, fn) -> dict:
    ev = json.loads(json.dumps(evidence))
    fn(next(r for r in ev["routes"] if r["id"] == route_id))
    return ev


def _request_for(request: dict, evidence: dict, route_id: str) -> dict:
    """The same release request, pointed at one route (controls only; never used to publish)."""
    req = json.loads(json.dumps(request))
    route = next(r for r in evidence["routes"] if r["id"] == route_id)
    req["artifact"]["loading_route"] = route_id
    req["artifact"]["form"] = route["form"]
    return req


def gate_controls(request: dict, evidence: dict) -> list:
    """The gate must be able to pass, and must fail for each individual reason."""
    def all_exec(route):
        for p in route["prerequisites"]:
            p["evidence"] = "EXEC"
        route["starts_at_normal_boot"] = True

    cases = []
    ev = _mutate(evidence, "B", all_exec)
    cases.append(("B", "normal-boot route with all prerequisites EXEC is accepted", ev, True))

    def sibling_recovery(route):
        all_exec(route)
        next(p for p in route["prerequisites"]
             if p["id"] == "recovery_card_removal_fallback")["evidence"] = "SIBLING"
    cases.append(("B", "sibling-model recovery evidence is rejected",
                  _mutate(evidence, "B", sibling_recovery), False))

    def re_entry(route):
        all_exec(route)
        next(p for p in route["prerequisites"] if p["id"] == "bootloader_marker_semantics")[
            "evidence"] = "RE"
    cases.append(("B", "firmware-derived entry evidence is rejected",
                  _mutate(evidence, "B", re_entry), False))

    def no_source(route):
        all_exec(route)
        route["prerequisites"][0]["source"] = "docs/DOES_NOT_EXIST.md"
    cases.append(("B", "an uncited prerequisite is rejected", _mutate(evidence, "B", no_source),
                  False))

    def menu_as_normal_boot(route):
        all_exec(route)
        route["starts_at_normal_boot"] = True
        route["form"] = "fir-updater"
    cases.append(("A", "the updater menu relabelled as normal boot is rejected",
                  _mutate(evidence, "A", menu_as_normal_boot), False))

    def recovery_dropped(route):
        all_exec(route)
        route["prerequisites"] = [p for p in route["prerequisites"]
                                  if p["id"] != "recovery_card_removal_fallback"]
    cases.append(("B", "a dropped alpha criterion is rejected",
                  _mutate(evidence, "B", recovery_dropped), False))

    def startup_optional(route):
        all_exec(route)
        p = next(p for p in route["prerequisites"] if p["id"] == "alpha_payload_startup")
        p["required"], p["evidence"] = False, "UNKNOWN"
    cases.append(("B", "an alpha criterion marked not required is rejected",
                  _mutate(evidence, "B", startup_optional), False))

    out = []
    for rid, name, ev, want in cases:
        got = evaluate_gate(_request_for(request, ev, rid), ev)["route_supported"]
        if got != want:
            raise CheckError("gate control %r returned route_supported=%s, expected %s"
                             % (name, got, want))
        out.append({"control": name, "route_supported": got, "expected": want, "result": "ok"})

    # Even with a fully evidenced route, the reference container must not be published as alpha.
    ev = _mutate(evidence, "B", all_exec)
    got = evaluate_gate(_request_for(request, ev, "B"), ev)
    if got["deployable"]:
        raise CheckError("control failed: a non-alpha container became deployable")
    out.append({"control": "the reference container is never published as the alpha",
                "deployable": False, "expected": False, "result": "ok"})
    return out


# ----------------------------------------------------------------- staging and records
def component(stage: Path, path: Path, kind: str, status: str, notes: str) -> dict:
    return {"name": "%s:%s" % (kind, path.name), "path": path.relative_to(stage).as_posix(),
            "kind": kind, "status": status, "sha256": sha256_file(path),
            "size_bytes": path.stat().st_size, "notes": notes}


def write_json(path: Path, obj: dict) -> None:
    path.write_text(json.dumps(obj, indent=2, sort_keys=True) + "\n", encoding="utf-8")


def write_sums(stage: Path) -> None:
    lines = []
    for p in sorted(stage.rglob("*")):
        if p.is_file() and p.name != "SHA256SUMS":
            lines.append("%s  %s" % (sha256_file(p), p.relative_to(stage).as_posix()))
    (stage / "SHA256SUMS").write_text("\n".join(lines) + "\n", encoding="utf-8")


def source_date_epoch(arg: str | None) -> str:
    if arg:
        return arg
    env = os.environ.get("SOURCE_DATE_EPOCH")
    if env:
        return env
    epoch = git("log", "-1", "--format=%ct")
    must(epoch.isdigit(), "git returned no commit time (%r); pass --source-date-epoch" % epoch)
    return epoch


def detect_platform() -> str:
    return "%s-%s" % (platform.system().lower(), platform.machine().lower())


def tool_line(cmd) -> str:
    try:
        return run(cmd).strip().splitlines()[0]
    except Exception as exc:
        return "unavailable: %s" % exc


def main(argv=None) -> int:
    here = REPO / "release" / "fir"
    default_release = here / "v0.1.0-alpha"
    ap = argparse.ArgumentParser(description="offline FIR release pipeline (no deployment)")
    ap.add_argument("--official-fir", help="Canon 30D 1.0.6 FIR (encrypted)")
    ap.add_argument("--official-dec", help="its decryption (operator-owned)")
    ap.add_argument("--gate-only", action="store_true",
                    help="re-evaluate the committed loading gate and release records only; "
                         "no Canon files are read")
    ap.add_argument("--keys", default="artifacts/recovered_scratchpad/tools",
                    help="directory holding k1.bin and k2.bin (fw2 key tables)")
    ap.add_argument("--release-dir", default=str(default_release))
    ap.add_argument("--dist", default=str(REPO / "dist"))
    ap.add_argument("--source-date-epoch", default=None)
    ap.add_argument("--skip-arm", action="store_true", help="skip the ARM executable stage")
    ap.add_argument("--no-release-copy", action="store_true")
    ap.add_argument("--allow-reference-drift", action="store_true",
                    help="do not fail when the rebuilt container differs from the archived "
                         "hardware-verified reference (toolchain drift); it is still recorded")
    args = ap.parse_args(argv)
    release_dir = Path(args.release_dir).resolve()
    request, evidence = load_records(release_dir)

    check_request_matches_build(request)
    if args.gate_only:
        gate = evaluate_gate(request, evidence)
        gate["controls"] = gate_controls(request, evidence)
        committed = json.loads((release_dir / "GATE.json").read_text(encoding="utf-8"))
        for key in ("deployable", "verdict", "route_supported", "payload_is_alpha"):
            must(committed.get(key) == gate.get(key),
                 "committed GATE.json disagrees with the gate on %r" % key)
        must(len(committed.get("controls", [])) == len(gate["controls"]),
             "committed GATE.json does not record every gate control")
        print(json.dumps({"verdict": gate["verdict"], "deployable": gate["deployable"],
                          "blocking": [b["kind"] for b in gate["blocking_reasons"]],
                          "controls": len(gate["controls"])}, indent=2, sort_keys=True))
        print("committed release record matches the gate")
        return 0 if gate["deployable"] else 2

    if not args.official_fir or not args.official_dec:
        ap.error("--official-fir and --official-dec are required (or use --gate-only)")
    enc_path, dec_path = Path(args.official_fir), Path(args.official_dec)
    keys = Path(args.keys)
    k1 = (keys / "k1.bin").read_bytes()
    k2 = (keys / "k2.bin").read_bytes()
    enc, dec = enc_path.read_bytes(), dec_path.read_bytes()
    version = request["release"]

    stage = Path(args.dist) / ("silver-lantern-%s-fir-%s" % (version, detect_platform()))
    work = Path(args.dist) / ("_fir-release-work-%s" % version)
    for p in (stage, work):
        if p.exists():
            shutil.rmtree(p)
    stage.mkdir(parents=True)
    (stage / "checks").mkdir()
    (stage / "logs").mkdir()

    print("1/7 stock container")
    stock = stock_checks(enc, dec, k1, k2)
    directory = parse_directory(dec)
    (stage / "checks" / "stock-container.json").write_text(
        json.dumps({"header": stock, "directory": directory}, indent=2, sort_keys=True) + "\n",
        encoding="utf-8")
    print("    model 0x80000234  version 1.0.6  %d items  round-trip byte-identical  "
          "Canon's own check: accept (corrupt copy rejected)" % len(directory["items"]))

    print("2/7 compatibility")
    load = derive_load_base(dec)
    ident = identity_fingerprint(dec, directory["items"])
    vgate = version_gate(request["fir"]["version"], stock["version"])
    run_base = int(load["payload_run_base"], 16)
    compat = {"load": load, "identity": ident, "version_gate": vgate,
              "payload_run_base": "0x%08X" % run_base}
    print("    load base %s, payload runs at %s; fingerprint %d/%d points; version %s > %s"
          % (load["load_base"], load["payload_run_base"], len(ident["points"]),
             len(ident["points"]), vgate["candidate"], vgate["installed"]))

    print("3/7 container build (twice)")
    imports = []
    for tag in ("a", "b"):
        out = work / ("payload-" + tag)
        built = build_payload(out)
        imports.append(built)
        fir = pack(dec, built["blob"], k1, k2, request["fir"]["version"])
        (out / "30D00107.FIR").write_bytes(fir)
        imports[-1]["fir"] = fir
    must(imports[0]["blob"] == imports[1]["blob"], "payload build is not reproducible")
    must(imports[0]["fir"] == imports[1]["fir"], "container build is not reproducible")
    fir, blob = imports[0]["fir"], imports[0]["blob"]
    link_base = elf_load_base(work / "payload-a" / "sl_diag.elf")
    must(link_base == cfw_fir.LOAD, "payload ELF is linked at 0x%08X, expected 0x%08X"
         % (link_base, cfw_fir.LOAD))
    must(run_base == link_base + RUN_OFFSET,
         "payload run base 0x%08X is not link base 0x%08X + 0x30" % (run_base, link_base))
    compat["payload_link_base"] = "0x%08X" % link_base
    compat["payload_position_independent"] = True
    (stage / "checks" / "compatibility.json").write_text(
        json.dumps(compat, indent=2, sort_keys=True) + "\n", encoding="utf-8")
    ref = request["reference_container"]
    reference_match = (sha256_bytes(fir) == ref["fir_sha256"]
                       and sha256_bytes(blob) == ref["blob_sha256"])
    if not reference_match and not args.allow_reference_drift:
        raise CheckError("rebuilt container does not match the archived hardware-verified "
                         "reference (%s/%s); pass --allow-reference-drift to record drift"
                         % (sha256_bytes(fir)[:16], sha256_bytes(blob)[:16]))
    print("    %d B payload, %d B container, double build identical, archived reference: %s"
          % (len(blob), len(fir), "match" if reference_match else "drift"))

    print("4/7 ARM executable")
    if args.skip_arm:
        arm = {"skipped": True}
        arm_second = None
    else:
        arm = arm_build()
        arm_second = arm_build()
        must(all(arm[k] == arm_second[k] for k in ARM_ARTIFACTS),
             "ARM build is not reproducible")
        (stage / "logs" / "arm-build.log").write_text(arm["log"], encoding="utf-8")
        print("    %s; double build identical" % arm["target"])

    print("5/7 artifact integrity")
    loaded, ks = cfw_fir.load(enc, dec)          # header + flasher only, as Canon loads it
    rom = item_bytes(dec, directory["items"], "MAIN_FIRMWARE")
    container = verify_container(fir, bytes(loaded), blob, ks, stock, run_base, rom)
    auditor = audit_selfcheck(bytes(loaded), ks, rom)
    (stage / "checks" / "container.json").write_text(
        json.dumps({"container": container, "auditor": auditor}, indent=2, sort_keys=True) + "\n",
        encoding="utf-8")
    print("    payload byte-exact, checksum ok, %d audit facts + %d controls live, "
          "rules %s only" % (auditor["facts"], auditor["fact_controls"] + auditor["audit_controls"],
                             "".join(container["transition_audit"]["fails"])))

    print("6/7 staging")
    refdir = stage / "reference"
    refdir.mkdir()
    (refdir / "30D00107.FIR").write_bytes(fir)
    (refdir / "sl_diag.bin").write_bytes(blob)
    shutil.copy2(work / "payload-a" / "sl_diag.elf", refdir / "sl_diag.elf")
    shutil.copy2(work / "payload-a" / "build.log", stage / "logs" / "payload-build.log")
    if not args.skip_arm:
        (stage / "arm").mkdir()
        for name, path in arm_paths().items():
            shutil.copy2(path, stage / "arm" / name)

    print("7/7 loading gate")
    gate = evaluate_gate(request, evidence)
    gate["controls"] = gate_controls(request, evidence)
    gate["reference_container"] = {
        "name": ref["name"], "fir_sha256": sha256_bytes(fir),
        "classification": "container-fidelity fixture, not the alpha, not deployable",
        "archived_reference_match": reference_match,
    }
    gate["artifacts"] = {"container": "reference/30D00107.FIR", "payload": "reference/sl_diag.bin"}
    if not gate["deployable"]:
        gate["artifacts"]["deployable"] = None

    components = [
        component(stage, refdir / "30D00107.FIR", "fir-container", "withheld-research",
                  "Custom-code FIR container built from the stock 1.0.6 header; reference "
                  "payload, not the alpha; not deployable."),
        component(stage, refdir / "sl_diag.bin", "payload-binary", "verified-not-loadable",
                  "Reference diagnostic payload (payload/src): linked at 0x00800000, executed "
                  "from the flasher slot at 0x00800030; position-independent, verified by "
                  "emulation. Not the alpha payload."),
        component(stage, refdir / "sl_diag.elf", "payload-elf", "verified-not-loadable",
                  "Reference payload ELF."),
    ]
    if not args.skip_arm:
        components += [
            component(stage, stage / "arm" / "libslruntime.a", "arm-artifact", "verified-not-loadable",
                      "Integrated portable runtime library for armv5te; no evidenced 30D loader."),
            component(stage, stage / "arm" / "sl_alpha.elf", "arm-artifact", "verified-not-loadable",
                      "Integrated alpha executable for qemu-arm user mode (SIMULATED services); "
                      "not a firmware image; no evidenced 30D loader."),
            component(stage, stage / "arm" / "sl_30d.o", "arm-artifact", "verified-not-loadable",
                      "EOS 30D platform adapter object; no evidenced 30D loader."),
        ]

    epoch = source_date_epoch(args.source_date_epoch)
    tree_status = git_or_undetermined("status", "--porcelain")
    build_info = {
        "product": request["product"], "release": version,
        "git_commit": git_or_undetermined("rev-parse", "HEAD"),
        "git_branch": git_or_undetermined("rev-parse", "--abbrev-ref", "HEAD"),
        # Records reproduce only from a clean tree at git_commit (ledger SL-035).
        "git_tree_clean": tree_status if tree_status == "undetermined" else tree_status == "",
        "source_date_epoch": epoch,
        "build_time_utc": datetime.datetime.fromtimestamp(
            int(epoch), tz=datetime.timezone.utc).isoformat().replace("+00:00", "Z"),
        "platform": detect_platform(), "python": sys.version.split()[0],
        "toolchain": {"arm_gcc": tool_line(["arm-none-eabi-gcc", "--version"]),
                      "make": tool_line(["make", "--version"]),
                      "uname": tool_line(["uname", "-a"])},
        "inputs": {"official_fir_sha256": stock["sha256"],
                   "official_decrypted_sha256": stock["decrypted_sha256"],
                   "keystream_period": stock["keystream_period"],
                   "reference_payload_sha256": ref["blob_sha256"]},
        "build_commands": ["bash payload/build.sh (OUT=<stage>/payload)",
                           "python3 tools/fir_build.py (in-process pack)",
                           "make -C runtime clean && make -C runtime arm",
                           "python3 tools/fir_release.py (this run)"],
        "reproducibility": {
            "container_double_build_identical": True,
            "arm_double_build_identical": (not args.skip_arm),
            "archived_reference_match": reference_match,
            "notes": ["The container embeds no timestamp; its bytes depend only on the stock "
                      "1.0.6 file, the payload build and the version string.",
                      "ARM artifact hashes depend on arm-none-eabi-gcc; the version is recorded "
                      "in toolchain.",
                      "SOURCE_DATE_EPOCH only affects these records, never an artifact."],
        },
        "no_deployment": "No camera, CF card, flash, NVRAM or MPU was accessed or written.",
    }
    write_json(stage / "GATE.json", gate)
    if build_info["git_commit"] == "undetermined":
        build_info["reproducibility"]["notes"].append(
            "git metadata was unreadable in this environment; artifact bytes are unaffected.")
    write_json(stage / "BUILD_INFO.json", build_info)
    components.append(component(stage, stage / "BUILD_INFO.json", "metadata", "informational",
                                "Build environment and reproducibility metadata."))
    components.append(component(stage, stage / "GATE.json", "metadata", "authoritative",
                                "Loading-architecture gate verdict."))

    manifest = {
        "schema": "silver-lantern.fir-release-manifest.v1",
        "product": request["product"], "release": version, "release_channel": "alpha",
        "platform": build_info["platform"], "git_commit": build_info["git_commit"],
        "source_date_epoch": epoch,
        "deployable": gate["deployable"],
        "verdict": gate["verdict"],
        "components": sorted(components, key=lambda c: c["path"]),
        "capability_boundary": {
            "deployable_artifact": "None. The loading gate withheld this release; see GATE.json.",
            "verified_offline": "Stock container round-trip, compatibility, container integrity, "
                                "transition audit and reproducibility all passed on host.",
            "camera": "No [EXEC]/[FEAT]/[PHOTO] claim is made or implied by this release.",
        },
    }
    write_json(stage / "MANIFEST.json", manifest)
    write_sums(stage)

    # Integrity self-check of the staged records.
    for line in (stage / "SHA256SUMS").read_text(encoding="utf-8").splitlines():
        digest, rel = line.split("  ", 1)
        must(sha256_file(stage / rel) == digest, "SHA256SUMS entry does not verify: %s" % rel)

    if not args.no_release_copy:
        for name in ("GATE.json", "MANIFEST.json", "BUILD_INFO.json", "SHA256SUMS"):
            shutil.copy2(stage / name, release_dir / name)
    shutil.rmtree(work)

    summary = {"stage": str(stage), "release": version, "verdict": gate["verdict"],
               "deployable": gate["deployable"], "container_sha256": sha256_bytes(fir),
               "manifest_sha256": sha256_file(stage / "MANIFEST.json"),
               "gate_sha256": sha256_file(stage / "GATE.json")}
    print(json.dumps(summary, indent=2, sort_keys=True))
    if gate["deployable"]:
        return 0
    print("WITHHELD: %s" % "; ".join(b["reason"] for b in gate["blocking_reasons"]))
    return 2


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except CheckError as exc:
        print("CHECK FAILED: %s" % exc, file=sys.stderr)
        raise SystemExit(1)
