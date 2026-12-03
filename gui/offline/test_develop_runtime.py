"""Exercise the actual six-page simulator and headless developer through its UI."""
import argparse
import hashlib
import os
from pathlib import Path
import shutil
import tempfile

from PIL import Image

from camera_sim import Simulator


def send(sim, *events):
    for event in events:
        sim.command(event)


def open_develop(sim):
    send(sim, "jump", "cw", "cw", "cw", "cw", "set")


def run(sim):
    for _ in range(500):
        if not sim.lib.sim_working(sim.handle):
            return sim.lib.sim_develop_status(sim.handle)
        sim.command("tick")
    raise AssertionError("develop job failed to settle")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--library", type=Path, required=True)
    args = parser.parse_args()
    profiles = Path(__file__).resolve().parents[2] / "engine" / "profiles"
    with tempfile.TemporaryDirectory(prefix="sl-headless-ui-") as directory:
        root = Path(directory)
        shutil.copyfile(profiles / "provia100f.film", root / "provia100f.film")
        supplied = os.environ.get("SL_TEST_CR2")
        source = root / ("CHART.CR2" if supplied else "CHART.PPM")
        if supplied:
            shutil.copyfile(supplied, source)
        else:
            pixels = bytes(range(256)) * (128 * 96 * 3 // 256)
            source.write_bytes(b"P6\n128 96\n255\n" + pixels)
        original_hash = hashlib.sha256(source.read_bytes()).digest()

        def simulator(output):
            sim = Simulator(args.library)
            sim.develop(root, source.name, output)
            open_develop(sim)
            return sim

        sim = simulator("FIRST.JPG")
        try:
            send(sim, "cw", "set", "cw", "cw", "set", "cw", "cw", "cw", "set")
            assert run(sim) == 0
            with Image.open(root / "FIRST.JPG") as image:
                image.load()
                assert image.size == ((3504, 2334) if supplied else (128, 96))
            # Running again must preserve the JPEG even if asked to replace it.
            jpeg = (root / "FIRST.JPG").read_bytes()
            send(sim, "set", "set")
            assert run(sim) == -11
            assert (root / "FIRST.JPG").read_bytes() == jpeg
        finally:
            sim.close()

        sim = simulator("AGAIN.JPG")
        try:
            send(sim, "ccw", "ccw", "set")
            assert run(sim) == 0
            assert (root / "AGAIN.JPG").read_bytes() == jpeg
        finally:
            sim.close()

        sim = simulator("NEUTRAL.JPG")
        try:
            send(sim, "cw", "set", "ccw", "ccw", "set", "cw", "cw", "cw", "set")
            assert run(sim) == 0
            assert (root / "NEUTRAL.JPG").read_bytes() != jpeg
        finally:
            sim.close()

        sim = simulator("CANCEL.JPG")
        try:
            send(sim, "ccw", "ccw", "set", "tick")
            partial = root / "CANCEL.JPG"
            assert sim.lib.sim_working(sim.handle) and partial.is_file()
            size = partial.stat().st_size
            send(sim, "full", "tick", "tick")
            assert partial.stat().st_size == size and sim.lib.sim_shots(sim.handle) == 1
            sim.command("tick")
            assert not partial.exists() and not sim.lib.sim_working(sim.handle)
        finally:
            sim.close()

        assert hashlib.sha256(source.read_bytes()).digest() == original_hash
    print("B3 real JPEG, recipe persistence, exclusive output and capture preemption passed")


if __name__ == "__main__":
    main()
