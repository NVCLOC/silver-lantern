"""Minimal, dependency-free CR2/TIFF metadata reader for the EOS 30D.

The reader is deliberately narrow: it understands the little-endian TIFF
containers, EXIF, Canon maker note fields and the lossless-JPEG header that the
30D uses.  It does not decode pixels; :mod:`tools.sensor_calibration.native`
does that.

All offsets are byte offsets in the CR2 file.  Canon maker-note values in the
30D are stored as absolute TIFF offsets; if an offset is outside the file the
reader retries relative to the maker-note start, which covers other layouts.
"""

from __future__ import annotations

from dataclasses import dataclass, field
from pathlib import Path
from typing import Any, Iterable

_TYPE_SIZES = {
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


class Cr2MetadataError(ValueError):
    """Raised when a file is not a readable little-endian CR2/TIFF."""


@dataclass(frozen=True)
class TiffEntry:
    tag: int
    type: int
    count: int
    value_offset: int
    inline_offset: int


@dataclass
class Cr2Metadata:
    path: Path
    file_size: int
    model: str
    make: str
    orientation: int
    iso: int | None
    exposure_time_s: float | None
    f_number: float | None
    datetime_original: str | None
    pixel_width: int | None
    pixel_height: int | None
    sensor_width: int | None
    sensor_height: int | None
    crop_left: int | None
    crop_top: int | None
    crop_right: int | None
    crop_bottom: int | None
    crop_width: int | None
    crop_height: int | None
    raw_offset: int | None
    raw_length: int | None
    slices: list[int]
    bits_per_sample: int | None
    compression: int | None
    ljpeg_width: int | None
    ljpeg_height: int | None
    ljpeg_components: int | None
    wb_rggb: list[int] | None
    white_balance_source: str | None
    raw_ifd_tags: dict[str, Any] = field(default_factory=dict)
    warnings: list[str] = field(default_factory=list)

    @property
    def is_eos_30d(self) -> bool:
        return "EOS 30D" in self.model.upper()

    @property
    def frame_width(self) -> int | None:
        if self.ljpeg_width and self.ljpeg_components:
            return self.ljpeg_width * self.ljpeg_components
        return None

    @property
    def frame_height(self) -> int | None:
        return self.ljpeg_height

    def as_dict(self) -> dict[str, Any]:
        return {
            "file": self.path.name,
            "file_size": self.file_size,
            "model": self.model,
            "make": self.make,
            "orientation": self.orientation,
            "iso": self.iso,
            "exposure_time_s": self.exposure_time_s,
            "f_number": self.f_number,
            "datetime_original": self.datetime_original,
            "pixel_width": self.pixel_width,
            "pixel_height": self.pixel_height,
            "sensor_width": self.sensor_width,
            "sensor_height": self.sensor_height,
            "crop": {
                "left": self.crop_left,
                "top": self.crop_top,
                "right": self.crop_right,
                "bottom": self.crop_bottom,
                "width": self.crop_width,
                "height": self.crop_height,
            },
            "raw": {
                "offset": self.raw_offset,
                "length": self.raw_length,
                "slices": self.slices,
                "bits_per_sample": self.bits_per_sample,
                "compression": self.compression,
                "ljpeg_width": self.ljpeg_width,
                "ljpeg_height": self.ljpeg_height,
                "ljpeg_components": self.ljpeg_components,
                "frame_width": self.frame_width,
                "frame_height": self.ljpeg_height,
            },
            "white_balance_rggb": self.wb_rggb,
            "white_balance_source": self.white_balance_source,
            "raw_ifd_tags": self.raw_ifd_tags,
            "warnings": list(self.warnings),
        }


class _Tiff:
    def __init__(self, data: bytes):
        self.data = data
        if len(data) < 16 or data[0:2] != b"II":
            raise Cr2MetadataError("not a little-endian TIFF/CR2 file")
        self.ifd0 = self.u32(4)
        self.raw_ifd = self.u32(12) if len(data) >= 16 else 0

    def u16(self, off: int) -> int:
        return int.from_bytes(self.data[off:off + 2], "little")

    def u32(self, off: int) -> int:
        return int.from_bytes(self.data[off:off + 4], "little")

    def entries(self, offset: int) -> list[TiffEntry]:
        if offset <= 0 or offset + 2 > len(self.data):
            return []
        n = self.u16(offset)
        if n > 1000:
            raise Cr2MetadataError(f"implausible IFD entry count {n} at {offset}")
        out: list[TiffEntry] = []
        for i in range(n):
            e = offset + 2 + 12 * i
            if e + 12 > len(self.data):
                raise Cr2MetadataError(
                    f"truncated IFD at {offset}: entry {i} of {n} runs past the file")
            tag = self.u16(e)
            typ = self.u16(e + 2)
            count = self.u32(e + 4)
            value = self.u32(e + 8)
            out.append(TiffEntry(tag, typ, count, value, e + 8))
        return out

    def get(self, entries: Iterable[TiffEntry], tag: int) -> TiffEntry | None:
        for e in entries:
            if e.tag == tag:
                return e
        return None

    def _payload(self, e: TiffEntry, base: int = 0) -> bytes:
        size = _TYPE_SIZES.get(e.type, 0) * e.count
        if size <= 0:
            return b""
        if size <= 4:
            off = e.inline_offset
        else:
            off = e.value_offset
            if off < 0 or off + size > len(self.data):
                # Some maker notes use offsets relative to the maker-note start.
                off = base + e.value_offset
            if off < 0 or off + size > len(self.data):
                raise Cr2MetadataError(
                    f"tag 0x{e.tag:04x} value outside file (offset {off}, size {size})"
                )
        return self.data[off:off + size]

    def shorts(self, e: TiffEntry, base: int = 0) -> list[int]:
        if e.type != 3:
            raise Cr2MetadataError(f"tag 0x{e.tag:04x} is not SHORT")
        raw = self._payload(e, base)
        return [int.from_bytes(raw[i:i + 2], "little") for i in range(0, len(raw), 2)]

    def longs(self, e: TiffEntry, base: int = 0) -> list[int]:
        if e.type not in (4, 9):
            raise Cr2MetadataError(f"tag 0x{e.tag:04x} is not LONG")
        raw = self._payload(e, base)
        return [int.from_bytes(raw[i:i + 4], "little", signed=(e.type == 9))
                for i in range(0, len(raw), 4)]

    def rational(self, e: TiffEntry, base: int = 0) -> float | None:
        if e.type not in (5, 10):
            return None
        raw = self._payload(e, base)
        if len(raw) < 8:
            return None
        num = int.from_bytes(raw[0:4], "little", signed=(e.type == 10))
        den = int.from_bytes(raw[4:8], "little", signed=(e.type == 10))
        return (num / den) if den else None

    def ascii(self, e: TiffEntry, base: int = 0) -> str:
        raw = self._payload(e, base)
        return raw.split(b"\x00", 1)[0].decode("ascii", "replace").strip()

    def bytes(self, e: TiffEntry, base: int = 0) -> bytes:
        return self._payload(e, base)


def _first_int(t: _Tiff, entries: list[TiffEntry], tag: int, base: int = 0) -> int | None:
    e = t.get(entries, tag)
    if not e:
        return None
    try:
        if e.type == 3:
            vals = t.shorts(e, base)
        elif e.type in (4, 9):
            vals = t.longs(e, base)
        elif e.type == 7:
            # UNDEFINED pointer-valued tags (for example MakerNote 0x927c).
            vals = [e.value_offset]
        else:
            return None
    except Cr2MetadataError:
        return None
    return vals[0] if vals else None


def _first_long(t: _Tiff, entries: list[TiffEntry], tag: int, base: int = 0) -> int | None:
    return _first_int(t, entries, tag, base)


def _first_short(t: _Tiff, entries: list[TiffEntry], tag: int, base: int = 0) -> int | None:
    return _first_int(t, entries, tag, base)


def _first_ascii(t: _Tiff, entries: list[TiffEntry], tag: int, base: int = 0) -> str | None:
    e = t.get(entries, tag)
    if not e:
        return None
    try:
        return t.ascii(e, base)
    except Cr2MetadataError:
        return None


def _parse_ljpeg_header(data: bytes, offset: int, length: int) -> dict[str, int] | None:
    """Find the lossless-JPEG SOF marker in the CR2 raw segment."""
    end = min(len(data), offset + length)
    i = max(0, offset)
    while i + 4 <= end:
        if data[i] != 0xFF:
            i += 1
            continue
        marker = data[i + 1]
        if marker in (0xD8, 0xD9) or 0xD0 <= marker <= 0xD7:
            i += 2
            continue
        if marker == 0xFF:
            i += 1
            continue
        if i + 4 > end:
            break
        seg_len = int.from_bytes(data[i + 2:i + 4], "big")
        if seg_len < 2 or i + 2 + seg_len > end:
            break
        # SOF0..SOF15, including SOF3 (lossless), but not DHT/JPG/DAC.
        if 0xC0 <= marker <= 0xCF and marker not in (0xC4, 0xC8, 0xCC):
            p = i + 4
            if p + 6 > end:
                break
            precision = data[p]
            height = int.from_bytes(data[p + 1:p + 3], "big")
            width = int.from_bytes(data[p + 3:p + 5], "big")
            ncomp = data[p + 5]
            return {
                "bits": precision,
                "width": width,
                "height": height,
                "components": ncomp,
                "predictor": None,
            }
        i += 2 + seg_len
    return None


def parse_cr2_metadata(path: str | Path) -> Cr2Metadata:
    path = Path(path)
    try:
        data = path.read_bytes()
    except OSError as exc:
        raise Cr2MetadataError(f"cannot read {path}: {exc}") from exc
    if len(data) < 16 or data[0:4] != b"II*\x00" or data[8:10] != b"CR":
        raise Cr2MetadataError(f"{path} is not a Canon CR2 file")

    t = _Tiff(data)
    ifd0 = t.entries(t.ifd0)
    if not ifd0:
        raise Cr2MetadataError(f"{path}: empty IFD0")

    model = _first_ascii(t, ifd0, 0x0110) or ""
    make = _first_ascii(t, ifd0, 0x010F) or ""
    orientation = _first_short(t, ifd0, 0x0112) or 1

    exif_entries: list[TiffEntry] = []
    exif_ptr = _first_long(t, ifd0, 0x8769)
    if exif_ptr:
        exif_entries = t.entries(exif_ptr)

    iso = _first_short(t, exif_entries, 0x8827)
    datetime_original = _first_ascii(t, exif_entries, 0x9003)
    exposure_time = None
    f_number = None
    e = t.get(exif_entries, 0x829A)
    if e:
        exposure_time = t.rational(e)
    e = t.get(exif_entries, 0x829D)
    if e:
        f_number = t.rational(e)
    pixel_width = _first_long(t, exif_entries, 0xA002)
    pixel_height = _first_long(t, exif_entries, 0xA003)

    maker_entries: list[TiffEntry] = []
    maker_ptr = _first_long(t, exif_entries, 0x927C)
    if maker_ptr:
        maker_entries = t.entries(maker_ptr)
    maker_base = maker_ptr or 0

    sensor = None
    e = t.get(maker_entries, 0x00E0)
    if e:
        try:
            vals = t.shorts(e, maker_base)
        except Cr2MetadataError:
            vals = []
        if len(vals) >= 9:
            # ExifTool documents these as 1-based indices; index 0 is a
            # version/count word in 30D files.
            sensor = {
                "width": vals[1],
                "height": vals[2],
                "left": vals[5],
                "top": vals[6],
                "right": vals[7],
                "bottom": vals[8],
            }

    wb_rggb = None
    wb_source = None
    e = t.get(maker_entries, 0x4001)  # Canon ColorData
    if e:
        try:
            vals = t.shorts(e, maker_base)
        except Cr2MetadataError:
            vals = []
        if len(vals) >= 67:
            # 30D ColorData carries the as-shot multipliers at 63..66.
            r, g1, g2, b = vals[63:67]
            if g1 == g2 and 512 <= g1 <= 4096 and g1 / 4 <= r <= g1 * 8 and g1 / 4 <= b <= g1 * 8:
                wb_rggb = [r, g1, g2, b]
                wb_source = "Canon ColorData (maker note 0x4001, indices 63..66)"

    raw_entries: list[TiffEntry] = []
    if t.raw_ifd:
        raw_entries = t.entries(t.raw_ifd)
    raw_offset = _first_long(t, raw_entries, 0x0111)
    raw_length = _first_long(t, raw_entries, 0x0117)
    compression = _first_short(t, raw_entries, 0x0103)
    slices: list[int] = []
    e = t.get(raw_entries, 0xC640)
    if e:
        try:
            slices = t.shorts(e, len(data))
        except Cr2MetadataError:
            slices = []

    ljpeg = None
    if raw_offset and raw_length:
        ljpeg = _parse_ljpeg_header(data, raw_offset, raw_length)
    bits = ljpeg["bits"] if ljpeg else _first_short(t, raw_entries, 0x0102)

    raw_tags: dict[str, Any] = {}
    for e in raw_entries:
        if e.tag in (0xC61A, 0xC61D, 0xC61F, 0xC620):
            try:
                raw_tags[f"0x{e.tag:04x}"] = t.longs(e) or t.shorts(e)
            except Cr2MetadataError:
                pass

    crop_left = crop_top = crop_right = crop_bottom = None
    crop_width = crop_height = None
    if sensor:
        crop_left = sensor["left"]
        crop_top = sensor["top"]
        crop_right = sensor["right"]
        crop_bottom = sensor["bottom"]
        crop_width = crop_right - crop_left + 1
        crop_height = crop_bottom - crop_top + 1

    warnings: list[str] = []
    if sensor and sensor["width"] != (ljpeg["width"] * ljpeg["components"] if ljpeg else sensor["width"]):
        warnings.append("SensorInfo width differs from LJPEG width x components")
    if sensor and sensor["height"] != (ljpeg["height"] if ljpeg else sensor["height"]):
        warnings.append("SensorInfo height differs from LJPEG height")
    if pixel_width and crop_width and pixel_width != crop_width:
        warnings.append(f"EXIF PixelXDimension {pixel_width} != SensorInfo crop width {crop_width}")
    if pixel_height and crop_height and pixel_height != crop_height:
        warnings.append(f"EXIF PixelYDimension {pixel_height} != SensorInfo crop height {crop_height}")

    return Cr2Metadata(
        path=path,
        file_size=len(data),
        model=model,
        make=make,
        orientation=orientation,
        iso=iso,
        exposure_time_s=exposure_time,
        f_number=f_number,
        datetime_original=datetime_original,
        pixel_width=pixel_width,
        pixel_height=pixel_height,
        sensor_width=sensor["width"] if sensor else None,
        sensor_height=sensor["height"] if sensor else None,
        crop_left=crop_left,
        crop_top=crop_top,
        crop_right=crop_right,
        crop_bottom=crop_bottom,
        crop_width=crop_width,
        crop_height=crop_height,
        raw_offset=raw_offset,
        raw_length=raw_length,
        slices=slices,
        bits_per_sample=bits,
        compression=compression,
        ljpeg_width=ljpeg["width"] if ljpeg else None,
        ljpeg_height=ljpeg["height"] if ljpeg else None,
        ljpeg_components=ljpeg["components"] if ljpeg else None,
        wb_rggb=wb_rggb,
        white_balance_source=wb_source,
        raw_ifd_tags=raw_tags,
        warnings=warnings,
    )
