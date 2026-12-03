"""EOS 30D offline simulator. Run 'make -C gui/offline simulator' from WSL."""
import argparse
import ctypes as ct
from pathlib import Path

from PIL import Image, ImageDraw

HERE = Path(__file__).resolve().parent
PALETTE = [(28, 30, 34), (40, 43, 48), (54, 58, 64), (224, 226, 230),
           (166, 172, 180), (229, 177, 88), (77, 81, 86), (239, 147, 137),
           (142, 196, 153)] + [(v, v, v) for v in (0, 42, 85, 128, 170, 213, 255)]
# The EOS 30D packed surface places the even pixel in the low nibble.
SWAP = bytes((i >> 4) | ((i & 15) << 4) for i in range(256))


class Simulator:
    def __init__(self, library):
        self.lib = ct.CDLL(str(library))
        api = {
            "new": (ct.c_void_p, []), "free": (None, [ct.c_void_p]),
            "display": (ct.c_char_p, [ct.c_void_p]),
            "pixels": (ct.c_void_p, [ct.c_void_p]),
            "command": (ct.c_int, [ct.c_void_p, ct.c_char_p]),
            "working": (ct.c_bool, [ct.c_void_p]),
            **{k: (ct.c_uint, [ct.c_void_p]) for k in ("commands", "shots", "jumps")},
        }
        for name, (result, args) in api.items():
            fn = getattr(self.lib, "sim_" + name)
            fn.restype, fn.argtypes = result, args
        self.handle = self.lib.sim_new()
        if not self.handle:
            raise MemoryError("Could not allocate simulator display")

    def close(self):
        if self.handle:
            self.lib.sim_free(self.handle)
            self.handle = None

    def develop(self, directory, original, output):
        import os

        attach = self.lib.sim_develop
        attach.restype = ct.c_int
        attach.argtypes = [ct.c_void_p, ct.c_char_p, ct.c_char_p, ct.c_char_p]
        status = attach(self.handle, os.fsencode(directory), os.fsencode(original), os.fsencode(output))
        if status:
            raise ValueError(f"Could not bind the offline developer (status {status})")
        self.lib.sim_develop_status.restype = ct.c_int
        self.lib.sim_develop_status.argtypes = [ct.c_void_p]

    def command(self, name):
        rows = self.lib.sim_command(self.handle, name.encode("ascii"))
        if rows < 0:
            raise ValueError(f"Unknown simulator event {name!r}")
        return rows

    @property
    def owner(self):
        return self.lib.sim_display(self.handle).decode("ascii")

    def image(self):
        if self.owner == "Silver Lantern":
            packed = ct.string_at(self.lib.sim_pixels(self.handle), 320 * 240 // 2)
            im = Image.frombytes("P", (320, 240), packed.translate(SWAP), "raw", "P;4")
            im.putpalette(bytes(v for rgb in PALETTE for v in rgb))
            return im.convert("RGB")
        im = Image.new("RGB", (320, 240), PALETTE[0])
        if self.owner != "LCD off":
            draw = ImageDraw.Draw(im)
            draw.text((16, 92), self.owner, fill=PALETTE[3])
            draw.text((16, 118), "Stock display (simulated)", fill=PALETTE[4])
            if self.owner == "Canon shooting":
                draw.text((16, 154), "JUMP opens Silver Lantern", fill=PALETTE[5])
        return im


def interactive(sim, file_developer=False):
    import tkinter as tk
    from tkinter import ttk
    from PIL import ImageTk

    root = tk.Tk()
    root.title("Silver Lantern  |  EOS 30D offline simulator")
    body = ttk.Frame(root, padding=12)
    body.grid()
    lcd = ttk.Label(body)
    lcd.grid(row=0, column=0, columnspan=6)
    stats = ttk.Label(body)
    stats.grid(row=1, column=0, columnspan=6, pady=6)
    bindings = [
        ("Rear dial -", "ccw", "bracketleft"), ("Rear dial +", "cw", "bracketright"),
        ("SET", "set", "Return"), ("JUMP", "jump", "j"), ("MENU", "menu", "m"),
        ("Playback", "play", "p"), ("Half press", "half", "h"), ("Release", "release", "r"),
        ("Full press", "full", "space"), ("Main dial -", "main-ccw", "comma"),
        ("Main dial +", "main-cw", "period"),
    ]

    def refresh():
        lcd.image = ImageTk.PhotoImage(sim.image().resize((640, 480), Image.Resampling.NEAREST))
        lcd.configure(image=lcd.image)
        stats.configure(text=f"{sim.owner}     Stock commands {sim.lib.sim_commands(sim.handle)}"
                             f"     Completed shots {sim.lib.sim_shots(sim.handle)}")

    timer = None

    def send(cmd):
        nonlocal timer
        old = sim.owner
        rows = sim.command(cmd)
        if rows or old != sim.owner or cmd != "tick":
            refresh()
        active = sim.lib.sim_working(sim.handle) or sim.owner in ("Exposing", "Writing to card")
        if active and timer is None:
            timer = root.after(16 if file_developer else 350, tick)
        elif not active and timer is not None:
            root.after_cancel(timer)
            timer = None

    def tick():
        nonlocal timer
        timer = None
        send("tick")

    for i, (caption, command, key) in enumerate(bindings):
        ttk.Button(body, text=caption, command=lambda c=command: send(c)).grid(
            row=2 + i // 6, column=i % 6, sticky="ew")
        # Physical keyboard shortcuts take precedence over a focused Tk button's
        # default Space/Return binding, so stock receives exactly one event.
        root.bind_class("CameraKeys", f"<KeyPress-{key}>",
                        lambda event, c=command: (send(c), "break")[1])
    if not file_developer:
        fixture = tk.BooleanVar(value=True)
        ttk.Checkbutton(body, text="Tone-strip reference loaded", variable=fixture,
                        command=lambda: send("reference-on" if fixture.get() else "reference-off")).grid(
                            row=4, column=0, columnspan=3, sticky="w", pady=6)
    ttk.Button(body, text="Revoke window", command=lambda: send("revoke")).grid(row=4, column=3)
    ttk.Button(body, text="LCD on/off", command=lambda: send("lcd")).grid(row=4, column=4)
    for widget in (root, body, *body.winfo_children()):
        widget.bindtags(("CameraKeys", *widget.bindtags()))
    refresh()
    root.mainloop()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--library", type=Path, default=HERE / "build/libslui.so")
    parser.add_argument("--events", nargs="*", help="run a physical input / stock event sequence")
    parser.add_argument("--png", type=Path, help="write final native-size LCD image")
    parser.add_argument("--storage", type=Path, help="host working directory with the RAW and film profiles")
    parser.add_argument("--original", help="filename of the selected RAW in storage")
    parser.add_argument("--output", help="new JPEG filename in storage")
    args = parser.parse_args()
    if any((args.storage, args.original, args.output)) and not all((args.storage, args.original, args.output)):
        parser.error("--storage, --original and --output are required together")
    sim = Simulator(args.library.resolve())
    try:
        if args.storage:
            sim.develop(args.storage.resolve(), args.original, args.output)
        if args.events is None and not args.png:
            interactive(sim, file_developer=args.storage is not None)
        else:
            for event in args.events or []:
                sim.command(event)
            if args.png:
                sim.image().save(args.png)
            print(f"{sim.owner}, stock commands {sim.lib.sim_commands(sim.handle)}, "
                  f"completed shots {sim.lib.sim_shots(sim.handle)}")
            if args.storage:
                print(f"Develop status {sim.lib.sim_develop_status(sim.handle)}")
    finally:
        sim.close()


if __name__ == "__main__":
    main()
