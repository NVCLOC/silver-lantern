#!/usr/bin/env python3
"""Negative controls for the experimental tile cache [HOST].

Each control rebuilds the test suite with one behaviour deliberately removed and
requires the suite to fail. A control that still passes means the corresponding
tests prove nothing.

GPLv2. Part of Silver Lantern.
"""
import os
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))

MUTATIONS = [
    (
        "scratch writes ignore the assigned tile slot",
        "sl_scratch.c",
        """    f = file_of_slot(c, t->slot);
    off = offset_of_slot(c, t->slot);
    st = c->store->write(""",
        """    f = file_of_slot(c, t->slot);
    off = 0; /* MUTATION */
    st = c->store->write(""",
    ),
    (
        "dirty frames are dropped instead of written back",
        "sl_scratch.c",
        """        st = write_tile(c, idx);
        if (st) return st;
        c->evictions_dirty++;""",
        """        st = SL_SCR_OK; /* MUTATION: dirty data dropped */
        c->tiles[idx].dirty = 0;
        c->evictions_dirty++;""",
    ),
    (
        "journal trusts a record without checking its output tile",
        "sl_journal.c",
        """            crc = sl_crc32(j->verify, j->tile_bytes);
            if (crc != r.crc) break;""",
        """            crc = sl_crc32(j->verify, j->tile_bytes);
            if (0 && crc != r.crc) break; /* MUTATION */""",
    ),
]

SOURCES = [
    "sl_scratch.c", "sl_journal.c", "sl_store_file.c", "sl_store_sim.c",
    "test_scratch.c",
]


def main() -> int:
    cc = os.environ.get("CC", "cc")
    tmp = tempfile.mkdtemp(prefix="sl_controls_")
    rejected = 0
    try:
        for i, (label, filename, old, new) in enumerate(MUTATIONS, 1):
            work = os.path.join(tmp, "m%d" % i)
            os.makedirs(work)
            for name in SOURCES:
                shutil.copy(os.path.join(HERE, name), os.path.join(work, name))
            path = os.path.join(work, filename)
            with open(path, "r", encoding="utf-8") as f:
                text = f.read()
            if text.count(old) != 1:
                print("CONTROL %d INVALID: anchor appears %d times" %
                      (i, text.count(old)))
                return 1
            with open(path, "w", encoding="utf-8") as f:
                f.write(text.replace(old, new))
            exe = os.path.join(work, "test_scratch")
            build = subprocess.run(
                [cc, "-O1", "-std=c99", "-Wall", "-Wextra",
                 "-Wno-unused-parameter", "-I", HERE, "-o", exe] + SOURCES,
                cwd=work, capture_output=True, text=True)
            if build.returncode != 0:
                print("CONTROL %d BUILD FAILED: %s" % (i, label))
                print(build.stderr.strip())
                return 1
            run = subprocess.run([exe], cwd=work, capture_output=True, text=True)
            if run.returncode == 0:
                print("CONTROL %d NOT REJECTED: %s" % (i, label))
                return 1
            rejected += 1
            print("CONTROL %d rejected: %s" % (i, label))
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    print("\n== %d/%d negative controls rejected ==" % (rejected, len(MUTATIONS)))
    return 0 if rejected == len(MUTATIONS) else 1


if __name__ == "__main__":
    sys.exit(main())
