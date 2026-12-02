"""Read-only TIFF/EXIF inspection for CR2 exposure sequences.

The engine's ``cr2_meta`` parser deliberately covers only the tags the RAW
decoder needs (model, crop, white balance, entropy offsets). The desktop
darkroom additionally needs capture time, shutter, aperture, ISO and focal
length for inspection and ordering, so this module reads those standard EXIF
tags without touching the image pipeline or the original file.
"""

from __future__ import annotations

import struct
from dataclasses import dataclass, field
from datetime import datetime
from pathlib import Path
from typing import Any

MAX_IFD_ENTRIES = 1024
MAX_VALUE_BYTES = 16 * 1024 * 1024

_TYPE_SIZE = {
    1: 1,   # BYTE
    2: 1,   # ASCII
    3: 2,   # SHORT
    4: 4,   # LONG
    5: 8,   # RATIONAL
    6: 1,   # SBYTE
    7: 1,   # UNDEFINED
    8: 2,   # SSHORT
    9: 4,   # SLONG
    10: 8,  # SRATIONAL
    11: 4,  # FLOAT
    12: 8,  # DOUBLE
}


@dataclass
class ExifInfo:
    model: str = ""
    captured_at: datetime | None = None
    captured_text: str = ""
    exposure_seconds: float | None = None
    fnumber: float | None = None
    iso: int | None = None
    focal_mm: float | None = None
    exposure_bias_ev: float | None = None
    lens: str = ""
    orientation: int | None = None
    pixel_width: int | None = None
    pixel_height: int | None = None
    error: str = ""
    raw: dict[str, Any] = field(default_factory=dict)

    def sort_time(self, fallback: float) -> float:
        if self.captured_at is not None:
            return self.captured_at.timestamp()
        return fallback

    def to_dict(self) -> dict[str, Any]:
        return {
            "model": self.model,
            "captured_at": self.captured_at.isoformat(sep=" ") if self.captured_at else "",
            "exposure_seconds": self.exposure_seconds,
            "fnumber": self.fnumber,
            "iso": self.iso,
            "focal_mm": self.focal_mm,
            "exposure_bias_ev": self.exposure_bias_ev,
            "lens": self.lens,
            "orientation": self.orientation,
            "pixel_width": self.pixel_width,
            "pixel_height": self.pixel_height,
            "error": self.error,
        }


def _read_at(f, offset: int, size: int) -> bytes:
    if offset < 0 or size < 0 or size > MAX_VALUE_BYTES:
        raise ValueError("invalid EXIF read")
    f.seek(offset)
    data = f.read(size)
    if len(data) != size:
        raise ValueError("truncated EXIF data")
    return data


def _decode_values(data: bytes, endian: str, typ: int, count: int):
    if typ == 2:
        return data.split(b"\x00", 1)[0].decode("utf-8", "replace")
    if typ in (1, 6, 7):
        return list(data) if typ != 7 else data
    if typ in (3, 8):
        return list(struct.unpack(endian + ("H" if typ == 3 else "h") * count, data))
    if typ in (4, 9):
        return list(struct.unpack(endian + ("I" if typ == 4 else "i") * count, data))
    if typ in (5, 10):
        nums = struct.unpack(endian + ("I" if typ == 5 else "i") * (count * 2), data)
        return [(nums[i], nums[i + 1]) for i in range(0, len(nums), 2)]
    if typ == 11:
        return list(struct.unpack(endian + "f" * count, data))
    if typ == 12:
        return list(struct.unpack(endian + "d" * count, data))
    return data


def _read_ifd(f, endian: str, offset: int) -> dict[int, tuple[int, Any]]:
    count_raw = _read_at(f, offset, 2)
    count = struct.unpack(endian + "H", count_raw)[0]
    count = min(count, MAX_IFD_ENTRIES)
    entries_raw = _read_at(f, offset + 2, count * 12)
    result: dict[int, tuple[int, Any]] = {}
    for i in range(count):
        e = entries_raw[i * 12:(i + 1) * 12]
        tag, typ, n = struct.unpack(endian + "HHI", e[:8])
        if typ not in _TYPE_SIZE:
            continue
        n = min(n, MAX_IFD_ENTRIES * 8)
        size = _TYPE_SIZE[typ] * n
        if size <= 4:
            value_bytes = e[8:8 + size]
        else:
            value_offset = struct.unpack(endian + "I", e[8:12])[0]
            try:
                value_bytes = _read_at(f, value_offset, size)
            except (OSError, ValueError):
                continue
        try:
            result[tag] = (typ, _decode_values(value_bytes, endian, typ, n))
        except (struct.error, ValueError):
            continue
    return result


def _first(values: Any) -> Any:
    if isinstance(values, list) and values:
        return values[0]
    return values


def _rational(values: Any) -> float | None:
    pair = _first(values)
    if isinstance(pair, tuple) and len(pair) == 2:
        num, den = pair
        if den:
            return float(num) / float(den)
    return None


def _text(values: Any) -> str:
    return values.strip() if isinstance(values, str) else ""


def _parse_datetime(text: str) -> datetime | None:
    text = text.strip()
    for fmt in ("%Y:%m:%d %H:%M:%S", "%Y-%m-%d %H:%M:%S", "%Y:%m:%d %H:%M:%S.%f"):
        try:
            return datetime.strptime(text[:26], fmt)
        except ValueError:
            continue
    return None


class _Window:
    """Read-only view of ``size`` bytes at ``base`` of an open file, so a CR2
    embedded in an SLN container is parsed in place with its own offsets."""

    def __init__(self, f, base: int, size: int | None):
        self.f, self.base, self.size, self.pos = f, base, size, 0

    def seek(self, offset: int) -> None:
        self.pos = offset

    def read(self, n: int) -> bytes:
        if self.size is not None:
            n = max(0, min(n, self.size - self.pos))
        self.f.seek(self.base + self.pos)
        return self.f.read(n)


def read_exif(path: str | Path, base: int = 0, size: int | None = None) -> ExifInfo:
    """Return best-effort EXIF metadata. Never raises for unreadable files.

    ``base``/``size`` select an embedded CR2 (an SLN container entry)."""
    info = ExifInfo()
    p = Path(path)
    try:
        with p.open("rb") as raw:
            f = _Window(raw, base, size)
            header = _read_at(f, 0, 8)
            if header[:2] == b"II":
                endian = "<"
            elif header[:2] == b"MM":
                endian = ">"
            else:
                info.error = "not a TIFF/CR2 header"
                return info
            magic = struct.unpack(endian + "H", header[2:4])[0]
            if magic != 42:
                info.error = "not a TIFF/CR2 file"
                return info
            ifd0_offset = struct.unpack(endian + "I", header[4:8])[0]
            ifd0 = _read_ifd(f, endian, ifd0_offset)
            info.model = _text(ifd0.get(272, (0, ""))[1])
            orientation = _first(ifd0.get(274, (0, None))[1])
            info.orientation = orientation if isinstance(orientation, int) else None
            dt = _text(ifd0.get(306, (0, ""))[1])

            exif_ifd: dict[int, tuple[int, Any]] = {}
            exif_ptr = _first(ifd0.get(34665, (0, None))[1])
            if isinstance(exif_ptr, int) and exif_ptr:
                exif_ifd = _read_ifd(f, endian, exif_ptr)

            dt = _text(exif_ifd.get(36867, (0, dt))[1]) or dt
            info.captured_text = dt
            info.captured_at = _parse_datetime(dt)
            info.exposure_seconds = _rational(exif_ifd.get(33434, (0, None))[1])
            info.fnumber = _rational(exif_ifd.get(33437, (0, None))[1])
            iso = _first(exif_ifd.get(34855, (0, None))[1])
            info.iso = int(iso) if isinstance(iso, (int, float)) else None
            info.focal_mm = _rational(exif_ifd.get(37386, (0, None))[1])
            info.exposure_bias_ev = _rational(exif_ifd.get(37380, (0, None))[1])
            info.lens = _text(exif_ifd.get(42036, (0, ""))[1])
            pw = _first(exif_ifd.get(40962, (0, None))[1])
            ph = _first(exif_ifd.get(40963, (0, None))[1])
            info.pixel_width = int(pw) if isinstance(pw, (int, float)) else None
            info.pixel_height = int(ph) if isinstance(ph, (int, float)) else None
            info.raw = {
                "datetime_original": dt,
                "exposure_time": info.exposure_seconds,
                "fnumber": info.fnumber,
                "iso": info.iso,
                "focal_mm": info.focal_mm,
            }
    except (OSError, ValueError, struct.error) as exc:
        info.error = str(exc)
    return info


def format_shutter(seconds: float | None) -> str:
    if seconds is None or seconds <= 0:
        return "-"
    if seconds >= 1.0:
        return f"{seconds:g}s"
    return f"1/{round(1.0 / seconds):g}s"


def format_aperture(fnumber: float | None) -> str:
    if fnumber is None or fnumber <= 0:
        return "-"
    return f"f/{fnumber:g}"


def format_focal(mm: float | None) -> str:
    return f"{mm:g}mm" if mm else "-"
