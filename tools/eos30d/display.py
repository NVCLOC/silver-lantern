"""Decode the LCD and overlay outputs. Build a self-contained replay of the QEMU run."""
import base64
import io
import json
from pathlib import Path

import numpy as np
from PIL import Image


def rgb(y, u, v):
    arr = np.stack((y+1.402*v, y-.344136*u-.714136*v, y+1.772*u), -1)
    return Image.fromarray(arr.clip(0, 255).astype(np.uint8))


def lcd(data):
    """Model from q8_plane_fill. Ignore the 24 padding bytes per scanline."""
    p = np.frombuffer(data, dtype=np.uint8).reshape(240, 180, 6)[:, :176]
    y = p[:, :, [1, 3, 4, 5]].reshape(240, 704)
    u, v = (p[:, :, i].view(np.int8).repeat(4, axis=1) for i in (0, 2))
    return rgb(y, u, v)


def overlay(data):
    p = np.frombuffer(data, dtype=np.uint8)
    indices = np.stack((p[:-64] >> 4, p[:-64] & 15), -1).reshape(240, 720)
    table = p[-64:].reshape(16, 4).astype(int)
    return rgb(table[indices, 1], table[indices, 2]-128, table[indices, 3]-128)


def encode(image):
    f = io.BytesIO()
    image.save(f, format="PNG", optimize=True)
    return "data:image/png;base64," + base64.b64encode(f.getvalue()).decode("ascii")


def replay(path, frames, menu, sensor, cases):
    template = Path(__file__).with_name("replay.html").read_text(encoding="utf-8")
    data = dict(frames=[encode(i) for i in frames], menu=encode(overlay(menu)),
                mosaic=encode(Image.frombytes("L", (704, 240), sensor[:704*240])), cases=cases)
    path.write_text(template.replace("/*CAPTURE*/null", json.dumps(data)), encoding="utf-8")
