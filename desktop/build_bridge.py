#!/usr/bin/env python3
"""Build the native desktop bridge from the unmodified engine sources.

Usage (from the repository root):
    python desktop/build_bridge.py [--force]

The resulting executable is written to desktop/build/ and is not committed.
"""

from __future__ import annotations

import argparse
import sys
from pathlib import Path

# Allow running this file directly (python desktop/build_bridge.py).
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from desktop.darkroom import paths  # noqa: E402
from desktop.darkroom.engine import Bridge, EngineError  # noqa: E402


def main() -> int:
    parser = argparse.ArgumentParser(description="Build the Silver Lantern desktop bridge")
    parser.add_argument("--force", action="store_true", help="rebuild even when up to date")
    args = parser.parse_args()
    paths.ensure_dirs()
    bridge = Bridge()
    try:
        exe = bridge.ensure_built(force=args.force)
    except EngineError as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 1
    print(f"bridge: {exe}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
