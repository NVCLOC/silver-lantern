from __future__ import annotations

import os
from pathlib import Path


def cr2_fixture() -> Path | None:
    """The genuine EOS 30D CR2 the bridge tests use: $SL_TEST_CR2, else the repo fixture."""
    env = os.environ.get("SL_TEST_CR2")
    if env and Path(env).is_file():
        return Path(env)
    candidate = (Path(__file__).resolve().parents[2] / "artifacts" / "fixtures" / "canonraw"
                 / "IMG_8676.CR2")
    return candidate if candidate.is_file() else None


def second_cr2_fixture() -> Path | None:
    """A different CR2: $SL_TEST_CR2_2, else another file beside the first fixture."""
    env = os.environ.get("SL_TEST_CR2_2")
    if env and Path(env).is_file():
        return Path(env)
    first = cr2_fixture()
    if first is None:
        return None
    for candidate in sorted(first.parent.glob("*.CR2")):
        if candidate != first:
            return candidate
    return None
