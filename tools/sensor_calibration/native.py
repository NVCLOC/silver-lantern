"""Sensor-sample acquisition for calibration.

Two interchangeable backends are supported:

``engine``
    The repository's portable CR2/LJ92 decoder (``engine/src/cr2_decode.c``)
    compiled into a small shared library by ``build_native.sh``.  This is the
    preferred backend because it returns the unstripped sensor frame in sensor
    coordinates.

``dcraw``
    A fallback for machines without a C toolchain.  ``dcraw -E -4 -t 0``
    extracts the raw mosaic without demosaicing or rotation.  Values are
    cross-checked against the engine backend by the integration tests when both
    are available.

Neither backend writes to the source file.
"""

from __future__ import annotations

import ctypes
import hashlib
import os
import shutil
import subprocess
import threading
from dataclasses import dataclass
from pathlib import Path

import numpy as np

_PACKAGE_DIR = Path(__file__).resolve().parent
_DEFAULT_LIB = _PACKAGE_DIR / "build" / "libslcr2.so"
_BUILD_LOCK = threading.Lock()


class DecodeError(RuntimeError):
    """Raised when no backend can produce the sensor mosaic."""


@dataclass
class DecodeResult:
    samples: np.ndarray
    backend: str
    backend_version: str
    slices: list[int]
    reconstructed_slices: bool


def reconstruct_slices(
    samples: np.ndarray,
    slices: list[int] | None,
    *,
    expected_height: int | None = None,
    expected_width: int | None = None,
) -> np.ndarray:
    """Undo the CR2 vertical-slice layout.

    Canon stores the lossless-JPEG stream slice-major.  A 30D file has
    ``cr2_slice = [1, 1798, 1798]``: one full-height 1798-pixel slice followed
    by a second 1798-pixel slice.  The engine decoder returns the decoded
    stream in that order, so reconstructing the sensor frame is a reshape and
    concatenation.  ``dcraw -E`` already performs this step, which is why the
    two backends agree only after reconstruction.
    """
    if not slices or slices[0] == 0:
        return samples
    if len(slices) < 3:
        raise DecodeError(f"invalid CR2 slice table {slices!r}")
    n_first = int(slices[0])
    first_width = int(slices[1])
    last_width = int(slices[2])
    height = int(expected_height or samples.shape[0])
    total_width = n_first * first_width + last_width
    needed = total_width * height
    flat = samples.reshape(-1)
    if flat.size != needed:
        raise DecodeError(
            f"decoded stream has {flat.size} samples, need exactly {needed} for slices {slices}"
        )
    out = np.empty((height, total_width), dtype=samples.dtype)
    pos = 0
    for i in range(n_first):
        block = flat[pos:pos + first_width * height].reshape(height, first_width)
        out[:, i * first_width:(i + 1) * first_width] = block
        pos += first_width * height
    last = flat[pos:pos + last_width * height].reshape(height, last_width)
    out[:, n_first * first_width:] = last
    if expected_width is not None and total_width != expected_width:
        raise DecodeError(
            f"slice table yields width {total_width}, metadata says {expected_width}"
        )
    return out


def library_path() -> Path:
    override = os.environ.get("SL_CR2_LIB")
    if override:
        return Path(override)
    return _DEFAULT_LIB


def build_native(force: bool = False) -> Path:
    """Compile the engine-backed shared library. Returns its path."""
    out = library_path()
    if out.exists() and not force:
        return out
    with _BUILD_LOCK:
        if out.exists() and not force:
            return out
        script = _PACKAGE_DIR / "build_native.sh"
        if not script.exists():
            raise DecodeError(f"native build script missing: {script}")
        env = dict(os.environ)
        env.setdefault("CC", "cc")
        proc = subprocess.run(
            ["sh", str(script)],
            cwd=str(_PACKAGE_DIR.parent.parent),
            env=env,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
        )
        if proc.returncode != 0:
            raise DecodeError(
                "native decoder build failed:\n"
                f"stdout:\n{proc.stdout}\nstderr:\n{proc.stderr}"
            )
        if not out.exists():
            raise DecodeError(f"native decoder build did not create {out}")
        return out


def _sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as fh:
        for chunk in iter(lambda: fh.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


class _EngineBackend:
    def __init__(self, lib_path: Path):
        self.path = lib_path
        self.lib = ctypes.CDLL(str(lib_path))
        self.lib.sl_cr2_decode_raw.argtypes = [
            ctypes.c_char_p,
            ctypes.POINTER(ctypes.POINTER(ctypes.c_uint16)),
            ctypes.POINTER(ctypes.c_int),
            ctypes.POINTER(ctypes.c_int),
        ]
        self.lib.sl_cr2_decode_raw.restype = ctypes.c_int
        self.libc = ctypes.CDLL(None)
        self.libc.free.argtypes = [ctypes.c_void_p]
        self.version = _sha256_file(lib_path)

    def decode(self, path: Path) -> np.ndarray:
        ptr = ctypes.POINTER(ctypes.c_uint16)()
        width = ctypes.c_int()
        height = ctypes.c_int()
        rc = self.lib.sl_cr2_decode_raw(
            str(path).encode("utf-8"), ctypes.byref(ptr), ctypes.byref(width), ctypes.byref(height)
        )
        if rc != 0:
            raise DecodeError(f"engine decoder returned {rc} for {path}")
        if width.value <= 0 or height.value <= 0:
            if ptr:
                self.libc.free(ptr)
            raise DecodeError(f"engine decoder returned invalid dimensions for {path}")
        try:
            array = np.ctypeslib.as_array(
                ptr, shape=(height.value * width.value,)
            ).reshape(height.value, width.value)
            return array.copy()
        finally:
            self.libc.free(ptr)


class _DcrawBackend:
    version_cache: str | None = None

    def __init__(self, executable: str):
        self.executable = executable
        if _DcrawBackend.version_cache is None:
            proc = subprocess.run(
                [executable, "-i", "-v"], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True
            )
            line = next(
                (ln.strip() for ln in proc.stdout.splitlines() if "dcraw" in ln.lower() and "v" in ln.lower()),
                "",
            )
            _DcrawBackend.version_cache = line or "dcraw"
        self.version = _DcrawBackend.version_cache

    def decode(self, path: Path) -> np.ndarray:
        proc = subprocess.run(
            [self.executable, "-c", "-E", "-4", "-o", "0", "-t", "0", str(path)],
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
        )
        if proc.returncode != 0 or not proc.stdout:
            raise DecodeError(
                f"dcraw failed for {path}: {proc.stderr.decode('utf-8', 'replace').strip()}"
            )
        data = proc.stdout
        if not data.startswith(b"P5"):
            raise DecodeError(f"dcraw did not return a P5 PGM for {path}")
        # Parse the three PGM header tokens without splitting the binary payload.
        pos = 0
        tokens: list[bytes] = []
        while len(tokens) < 4:
            while pos < len(data) and data[pos:pos + 1].isspace():
                pos += 1
            if pos < len(data) and data[pos:pos + 1] == b"#":
                while pos < len(data) and data[pos:pos + 1] not in (b"\n", b"\r"):
                    pos += 1
                continue
            start = pos
            while pos < len(data) and not data[pos:pos + 1].isspace():
                pos += 1
            tokens.append(data[start:pos])
        if len(tokens) < 4 or tokens[0] != b"P5":
            raise DecodeError(f"malformed PGM from dcraw for {path}")
        pos += 1  # single whitespace byte after maxval (CRLF counts as one separator)
        if data[pos - 1:pos] == b"\r" and data[pos:pos + 1] == b"\n":
            pos += 1
        width = int(tokens[1])
        height = int(tokens[2])
        maxval = int(tokens[3])
        try:
            if maxval <= 255:
                array = np.frombuffer(data, dtype=np.uint8, count=width * height, offset=pos)
            else:
                array = np.frombuffer(data, dtype=">u2", count=width * height, offset=pos)
        except ValueError as exc:
            raise DecodeError(f"truncated PGM from dcraw for {path}: {exc}")
        if array.size != width * height:
            raise DecodeError(f"truncated PGM from dcraw for {path}")
        return array.reshape(height, width).astype(np.uint16, copy=True)


def _make_backend(prefer: str, allow_build: bool):
    if prefer in ("auto", "engine"):
        path = library_path()
        if not path.exists() and allow_build:
            try:
                path = build_native()
            except (DecodeError, OSError):
                if prefer == "engine":
                    raise
        if path.exists():
            try:
                return _EngineBackend(path)
            except OSError as exc:
                if prefer == "engine":
                    raise DecodeError(f"cannot load native decoder {path}: {exc}") from exc
    if prefer in ("auto", "dcraw"):
        exe = os.environ.get("SL_DCRAW") or shutil.which("dcraw")
        if exe:
            return _DcrawBackend(exe)
        if prefer == "dcraw":
            raise DecodeError("dcraw requested but not found on PATH")
    raise DecodeError(
        "no sensor decoder available: build the engine library with "
        "tools/sensor_calibration/build_native.sh, or install dcraw"
    )


def decode_raw(
    path: str | Path,
    *,
    prefer: str = "auto",
    allow_build: bool = True,
    slices: list[int] | None = None,
    expected_height: int | None = None,
    expected_width: int | None = None,
) -> DecodeResult:
    """Decode a CR2 into an unstripped 2-D uint16 sensor mosaic."""
    path = Path(path)
    backend = _make_backend(prefer, allow_build)
    samples = backend.decode(path)
    if slices is None or expected_height is None or expected_width is None:
        from .cr2 import parse_cr2_metadata

        meta = parse_cr2_metadata(path)
        if slices is None:
            slices = meta.slices
        if expected_height is None:
            expected_height = meta.ljpeg_height
        if expected_width is None:
            expected_width = meta.sensor_width or meta.frame_width
    reconstructed = False
    # dcraw -E already applies the slice layout; the engine decoder exposes the
    # slice-major stream and must be reconstructed here.
    if isinstance(backend, _EngineBackend):
        if slices and slices[0] != 0:
            samples = reconstruct_slices(
                samples,
                slices,
                expected_height=expected_height,
                expected_width=expected_width,
            )
            reconstructed = True
        elif expected_height is not None and expected_width is not None:
            if samples.shape != (expected_height, expected_width):
                raise DecodeError(
                    f"{type(backend).__name__} returned {samples.shape}, "
                    f"expected {(expected_height, expected_width)}"
                )
    elif expected_height is not None and expected_width is not None:
        if samples.shape != (expected_height, expected_width):
            raise DecodeError(
                f"{type(backend).__name__} returned {samples.shape}, "
                f"expected {(expected_height, expected_width)}"
            )
    return DecodeResult(
        samples=samples,
        backend=type(backend).__name__.removeprefix("_").removesuffix("Backend").lower(),
        backend_version=backend.version,
        slices=list(slices or []),
        reconstructed_slices=reconstructed,
    )
