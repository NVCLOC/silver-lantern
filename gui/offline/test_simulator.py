"""Black-box input sequences through the same host library used by the window."""
import argparse
from contextlib import contextmanager
from pathlib import Path

from PIL import Image

from camera_sim import HERE, PALETTE, Simulator

GOLD = HERE.parents[1] / "docs/evidence/r78_offline_ui"
PAGES = ("emulsion", "fusion", "exposure", "low-light", "develop", "system")


@contextmanager
def session(library):
    s = Simulator(library)
    try:
        yield s
    finally:
        s.close()


def send(s, *events):
    for event in events:
        s.command(event)


def capture(library, export):
    seen = {}
    if export:
        export.mkdir(parents=True, exist_ok=True)

    def frame(s, name):
        assert s.owner == "Silver Lantern"
        im = s.image()
        pixels = im.tobytes()
        assert im.size == (320, 240) and pixels not in seen.values(), name
        assert im.getpixel((0, 28)) == PALETTE[6] and im.getpixel((0, 29)) == PALETTE[0]
        seen[name] = pixels
        if export:
            im.save(export / f"{name}.png")
        else:
            with Image.open(GOLD / f"{name}.png") as ref:
                assert ref.convert("RGB").tobytes() == pixels, f"pixel mismatch: {name}"

    with session(library) as s:
        send(s, "jump")
        frame(s, "home")
        # Check the two nibbles of an actual focus edge individually.
        assert s.image().getpixel((8, 40)) == PALETTE[5]
        assert s.image().getpixel((9, 40)) == PALETTE[2]
        assert s.image().getpixel((5, 225)) == PALETTE[1]  # footer without LV focus
        send(s, *("cw",) * 6)  # tile 6 is the Live View position
        assert s.image().getpixel((5, 225)) == PALETTE[5], "live view focus not drawn"
        assert s.image().getpixel((7, 225)) == PALETTE[2]
        frame(s, "home-live-view")
        send(s, "cw")  # wrap to Emulsion
        for i, name in enumerate(PAGES):
            send(s, "set")
            frame(s, name)
            if i == 0:
                send(s, "set", "cw")
                frame(s, "edit-profile")
                send(s, "set")
            if i == 1:
                send(s, "set")
                frame(s, "fusion-locked")
                before = s.image().tobytes()
                assert s.command("cw") == 0 and s.image().tobytes() == before
                send(s, "set")
            if i == 4:
                send(s, "cw", "cw", "cw", "cw", "set", "tick")
                frame(s, "processing")
                send(s, "tick", "tick", "tick")
                frame(s, "complete")
                send(s, "set", "reference-off", "set", "tick")
                frame(s, "reference-error")
                send(s, "reference-on", "set", "set", *("tick",) * 4)
                assert s.image().tobytes() == seen["complete"]
                send(s, "set", "cw")  # Back below Test tone strip
            else:
                send(s, "ccw")  # wrap to Back
            send(s, "set", "cw")
        send(s, "set")
        frame(s, "live-view")
    return len(seen)


def arbitration(library):
    with session(library) as s:
        assert s.owner == "Canon shooting"
        assert s.command("cw") == 0 and s.command("expose") == 0
        for event, name in [("menu", "Canon menu"), ("play", "Canon playback"),
                            ("lcd", "LCD off"), ("hold", "Canon hold")]:
            send(s, event, "jump", "set", "jump")
            assert s.owner == name and s.command("expose") == 0
            send(s, event)
            assert s.owner == "Canon shooting"
        assert s.lib.sim_jumps(s.handle) == 2
        for event in ("menu", "play", "half", "full", "main-cw", "main-ccw", "other", "revoke"):
            send(s, "jump", "set", "set", "cw")  # tentative profile edit
            n = s.lib.sim_commands(s.handle)
            assert s.command(event) == 0 and s.owner != "Silver Lantern"
            assert s.lib.sim_commands(s.handle) == n + (event != "revoke")
            if event in ("menu", "play"):
                send(s, event)
            if event == "half":
                assert s.command("jump") == 0
                send(s, "release")
            if event == "full":
                send(s, "jump", "lcd", "tick")
                assert s.owner == "Writing to card"
                send(s, "set", "jump", "tick")
                assert s.owner == "LCD off" and s.lib.sim_shots(s.handle) == 1
                send(s, "lcd")
            send(s, "jump", "set", "set")
            default = s.image().tobytes()
            send(s, "cw")
            assert s.image().tobytes() != default
            send(s, "jump", "jump", "set", "set")
            assert s.image().tobytes() == default
            send(s, "jump")
        send(s, "jump", *("cw",) * 4, "set", *("cw",) * 4, "set", "tick")
        assert s.lib.sim_working(s.handle)
        send(s, "full", "jump", "tick", "jump", "tick")
        assert not s.lib.sim_working(s.handle) and s.lib.sim_shots(s.handle) == 2
        send(s, "jump", "shutdown", "jump", "cw", "set")
        assert s.owner == "Shutdown" and s.command("expose") == 0
    with session(library) as s:
        # The first shutter press in Canon menu or playback only returns to shooting.
        for mode, name in (("menu", "Canon menu"), ("play", "Canon playback")):
            for shutter in ("full", "half"):
                send(s, mode)
                assert s.owner == name
                assert s.command(shutter) == 0
                assert s.owner == "Canon shooting", f"{shutter} in {name} did not return to shooting"
        assert s.lib.sim_shots(s.handle) == 0, "shutter in menu or playback exposed"
    with session(library) as s:
        physical = ("jump", "ccw", "cw", "set", "menu", "play", "main-cw", "main-ccw",
                    "half", "full", "other")
        for n, event in enumerate(physical, 1):
            s.command(event)
            assert s.lib.sim_commands(s.handle) == n, event


def window(library):
    import tkinter as tk
    from unittest.mock import patch
    from camera_sim import interactive

    # Let Tk construct the real controls, type into the normal window and
    # run its scheduled processing, then dismiss it and propagate failures.
    root = tk.Tk()
    errors = []

    def check():
        try:
            root.focus_force()
            for key in ("j", "bracketright", "Return", "Return"):
                root.event_generate(f"<KeyPress-{key}>")
            assert sim.owner == "Silver Lantern"
            assert sim.lib.sim_commands(sim.handle) == 4
            assert sim.image().tobytes() == Image.open(GOLD / "fusion-locked.png").tobytes()
            body = root.winfo_children()[0]
            button = next(w for w in body.winfo_children()
                          if w.winfo_class() == "TButton" and w.cget("text") == "SET")
            button.focus_force()
            button.event_generate("<KeyPress-space>")
            button.event_generate("<KeyRelease-space>")
            assert sim.owner == "Exposing" and sim.lib.sim_commands(sim.handle) == 5
            # Dial traffic must not keep postponing the stock capture timer.
            for delay in range(100, 1201, 100):
                root.after(delay, lambda: root.event_generate("<KeyPress-bracketright>"))
        except BaseException as exc:
            errors.append(exc)
            root.destroy()

    def finished():
        try:
            assert sim.lib.sim_shots(sim.handle) == 1 and sim.owner == "Canon shooting"
        except BaseException as exc:
            errors.append(exc)
        finally:
            root.destroy()

    with session(library) as sim, patch.object(tk, "Tk", return_value=root):
        root.after(200, check)
        root.after(1600, finished)
        interactive(sim)
    if errors:
        raise errors[0]


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--library", type=Path, required=True)
    parser.add_argument("--export", type=Path)
    parser.add_argument("--window", action="store_true")
    args = parser.parse_args()
    arbitration(args.library)
    n = capture(args.library, args.export)
    if args.window:
        window(args.library)
    print(f"Stock routing and preemption passed; {n} distinct 320x240 frames "
          f"{'exported' if args.export else 'pixel-matched'}" + ("; Tk controls passed" if args.window else ""))
