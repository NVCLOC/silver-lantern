"""Optional desktop controls for the running QEMU guest. Requires Tk and ImageTk."""
import tkinter as tk
from tkinter import ttk
from PIL import ImageTk
from eos30d import display


class Panel:
    def __init__(self, count, frame):
        self.count, self.frame = count, frame
        self.root = tk.Tk()
        self.root.title("Virtual EOS 30D   /   QEMU   ·   Simulated sensor")
        self.root.resizable(False, False)
        self.answer = tk.IntVar()
        self.paused = False
        self.keys = {}
        self.root.protocol("WM_DELETE_WINDOW", lambda: self.answer.set(-1))
        self.root.bind("<Key>", self.key)
        self.root.bind("<Button-4>", lambda _: self.control("Left"))
        self.root.bind("<Button-5>", lambda _: self.control("Right"))
        self.screen = tk.Label(self.root, bg="black", bd=0)
        self.screen.pack()
        self.status = ttk.Label(self.root, padding=12)
        self.status.pack()
        self.row = ttk.Frame(self.root, padding=(12, 0, 12, 12))
        self.row.pack()

    def control(self, key):
        if key in self.keys:
            self.answer.set(self.keys[key])

    def key(self, event):
        if event.keysym == "Escape":
            self.answer.set(-1)
        else:
            self.control(event.keysym)
        return "break"

    def show(self, image):
        self.photo = ImageTk.PhotoImage(image.resize((720, 480)))
        self.screen.configure(image=self.photo)

    def prompt(self, text, buttons, timeout=None):
        self.status.configure(text=text)
        self.keys.clear()
        for item in self.row.winfo_children():
            item.destroy()
        for label, key, value in buttons:
            if value is not None:
                self.keys[key] = value
            btn = ttk.Button(self.row, text=label, command=lambda k=key: self.control(k),
                             state="disabled" if value is None else "normal", takefocus=False)
            btn.pack(side="left", padx=4)
        timer = self.root.after(timeout, self.answer.set, 0) if timeout else None
        self.root.wait_variable(self.answer)
        if timer:
            self.root.after_cancel(timer)
        if self.answer.get() < 0:
            raise SystemExit(0)
        return self.answer.get()

    def __call__(self, phase, mem):
        if phase == 1:
            self.show(display.overlay(mem[0x720000:0x720000+86464]))
            armed, live = mem[0xb00108], mem[0xb0010c]
            hint = "Dial back to Live View and press SET. Other pages are read-only."
            if live:
                hint = "SET opens Live View. Dial to Live View test and press SET to arm."
            if armed:
                hint = "Armed. Press JUMP to close the menu and open the virtual cleaning dialog."
            return self.prompt(hint, [
                ("Dial ↶", "Left", 0x82c), ("Dial ↷", "Right", 0x82b),
                ("SET", "Return", 0x812 if live else None), ("INFO", "i", 0x829),
                ("JUMP", "j", 0x810 if armed else None)])
        if phase == 2:
            self.paused = False
            return self.prompt("Simulated sensor cleaning   /   Mirror down   ·   Cancel retries the dialog.",
                               [("Cancel", "c", 1), ("OK", "Return", 2)])
        assert phase == 3
        index = mem[0xb00010]
        end = 0x3400000 + index*self.frame
        self.show(display.lcd(mem[end-self.frame:end]))
        while True:
            action = self.prompt(f"Simulated sensor   /   Mirror up   ·   Frame {index} of {self.count}",
                                 [("Resume" if self.paused else "Pause", "space", 1),
                                  ("Step", "Right", 2)], None if self.paused else 100)
            if action != 1:
                self.paused = action == 2
                return 0
            self.paused = not self.paused

    def finished(self):
        self.prompt("Stopped   /   Mirror down   ·   Last LCD frame held   ·   Both probe planes verified",
                    [("Restart", "Return", 1), ("Close", "Escape", -1)])
