#!/usr/bin/env python3
"""Negative controls for tools/fir_release.py.

Each mutant below must be rejected by the check it targets; the unmodified container must be
accepted. The gate controls come from fir_release itself, so the pipeline and this test agree.

Usage: test_fir_release.py --official-fir <30d00106.fir> --official-dec <30d106.dec>
       [--keys artifacts/recovered_scratchpad/tools]
GPLv2. Part of Silver Lantern.
"""
from __future__ import annotations

import argparse
import json
import shutil
import struct
import sys
import tempfile
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO / "tools"))

import cfw_fir                                            # noqa: E402
import fir_release as fr                                  # noqa: E402


class Rejected(Exception):
    pass


def expect_rejected(name, keyword, fn):
    try:
        fn()
    except (fr.CheckError, SystemExit) as exc:
        message = exc.code if isinstance(exc, SystemExit) and isinstance(exc.code, str) else str(exc)
        if keyword.lower() not in message.lower():
            raise SystemExit("FAIL %s: rejected, but for the wrong reason: %s" % (name, message))
        print("ok   %-42s rejected: %s" % (name, message[:72]))
        return
    raise SystemExit("FAIL %s: the check accepted a bad container" % name)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--official-fir", required=True)
    ap.add_argument("--official-dec", required=True)
    ap.add_argument("--keys", default="artifacts/recovered_scratchpad/tools")
    args = ap.parse_args()

    enc = Path(args.official_fir).read_bytes()
    dec = Path(args.official_dec).read_bytes()
    k1 = (Path(args.keys) / "k1.bin").read_bytes()
    k2 = (Path(args.keys) / "k2.bin").read_bytes()
    request, evidence = fr.load_records(REPO / "release" / "fir" / "v0.1.0-alpha")

    stock = fr.stock_checks(enc, dec, k1, k2)
    directory = fr.parse_directory(dec)
    load = fr.derive_load_base(dec)
    run_base = int(load["payload_run_base"], 16)
    canon, ks = cfw_fir.load(enc, dec)
    canon = bytes(canon)
    rom = fr.item_bytes(dec, directory["items"], "MAIN_FIRMWARE")

    tmp = Path(tempfile.mkdtemp(prefix="sl_fir_controls_"))
    try:
        blob = fr.build_payload(tmp / "payload")["blob"]
    finally:
        shutil.rmtree(tmp, ignore_errors=True)

    version = request["fir"]["version"]
    good = fr.pack(dec, blob, k1, k2, version)

    def verify(fir, blob_=blob):
        return fr.verify_container(fir, canon, blob_, ks, stock, run_base, rom)

    def mutate(fn, blob_=blob):
        img = fr.decrypt_ks(fir_build_bytes(blob_, version), ks)
        fn(img)
        struct.pack_into("<I", img, 0x20, cfw_fir.fsum(img))
        return fr.encrypt_ks(img, ks)

    def fir_build_bytes(blob_, ver):
        return fr.pack(dec, blob_, k1, k2, ver)

    # positive: the unmodified container passes every check
    result = verify(good)
    assert result["payload_embedded_exact"] and result["roundtrip_identical"]
    print("ok   %-42s accepted (payload byte-exact, audit %s only)"
          % ("unmodified reference container", "".join(result["transition_audit"]["fails"])))

    expect_rejected("wrong ModelID", "ModelID",
                    lambda: verify(mutate(lambda i: struct.pack_into("<I", i, 0, 0x80000235))))
    def break_checksum(img):
        struct.pack_into("<I", img, 0x20, cfw_fir.fsum(img) ^ 1)
    broken = bytearray(fr.decrypt_ks(fir_build_bytes(blob, version), ks))
    break_checksum(broken)
    expect_rejected("changed checksum field", "checksum",
                    lambda: verify(fr.encrypt_ks(broken, ks)))
    expect_rejected("version not greater than installed", "version",
                    lambda: verify(fir_build_bytes(blob, "1.0.6")))
    expect_rejected("payload region altered", "payload",
                    lambda: verify(mutate(lambda i: i.__setitem__(0x30, i[0x30] ^ 1))))
    expect_rejected("data offset does not follow the payload", "data offset",
                    lambda: verify(mutate(lambda i: struct.pack_into(
                        "<I", i, 0x28, struct.unpack_from("<I", i, 0x28)[0] + 4))))
    expect_rejected("header size field changed", "header size",
                    lambda: verify(mutate(lambda i: struct.pack_into("<I", i, 0x24, 0x40))))
    expect_rejected("payload holds an image-absolute literal", "image-absolute",
                    lambda: verify(fir_build_bytes(blob + struct.pack("<I", fr.LOAD), version),
                                   blob + struct.pack("<I", fr.LOAD)))
    expect_rejected("container larger than the stock flasher region", "larger than",
                    lambda: verify(fir_build_bytes(b"\0" * (stock["flasher_bytes"] + 0x40),
                                                   version),
                                   b"\0" * (stock["flasher_bytes"] + 0x40)))
    # ldr pc,[pc,#-4] ; .word 0xFF810000 -> enters Canon's boot path (audit rule H)
    expect_rejected("payload hands control to Canon's boot path", "violates",
                    lambda: verify(fir_build_bytes(struct.pack("<II", 0xE51FF004, 0xFF810000),
                                                   version),
                                   struct.pack("<II", 0xE51FF004, 0xFF810000)))
    # ldr r0,[pc,#4] ; str r0,[r0] ; b . ; .word 0xF8000004 -> stores to flash (audit rule F)
    flash_payload = struct.pack("<IIII", 0xE59F0004, 0xE5800000, 0xEAFFFFFE, 0xF8000004)
    expect_rejected("payload stores into flash space", "violates",
                    lambda: verify(fir_build_bytes(flash_payload, version), flash_payload))

    # stock container controls
    bad = bytearray(dec)
    bad[0x30 + 0x100] ^= 0xFF
    expect_rejected("stock image altered", "refusing",
                    lambda: fr.stock_checks(enc, bytes(bad), k1, k2))
    bad_keys = bytes([k1[0] ^ 1]) + k1[1:]
    expect_rejected("wrong fw2 key table", "keystream",
                    lambda: fr.stock_checks(enc, dec, bad_keys, k2))

    # gate controls and the real verdict
    controls = fr.gate_controls(request, evidence)
    for c in controls:
        print("ok   %-42s %s" % ("gate: " + c["control"], c["result"]))
    # the request may not relabel what the pipeline builds
    fr.check_request_matches_build(request)
    relabelled = json.loads(json.dumps(request))
    relabelled["fir"]["container_payload"] = request["alpha_payload"]
    expect_rejected("request relabels the diagnostic as the alpha", "only builds",
                    lambda: fr.check_request_matches_build(relabelled))
    reform = json.loads(json.dumps(request))
    reform["artifact"]["form"] = "autoload-binary"
    expect_rejected("request claims a form the pipeline does not build", "only builds",
                    lambda: fr.check_request_matches_build(reform))

    gate = fr.evaluate_gate(request, evidence)
    assert gate["deployable"] is False and gate["verdict"] == "WITHHELD"
    print("ok   %-42s %s (%s)" % ("real release record", gate["verdict"],
                                  ", ".join(b["kind"] for b in gate["blocking_reasons"])))
    assert [r["id"] for r in gate["routes"]] == ["A", "B", "C", "D"]
    print("ok   %-42s %s" % ("all four loading candidates recorded",
                             "/".join(r["id"] for r in gate["routes"])))
    print("all FIR release controls behaved as required")


if __name__ == "__main__":
    main()
