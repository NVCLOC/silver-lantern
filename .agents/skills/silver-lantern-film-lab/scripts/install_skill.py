#!/usr/bin/env python3
"""Install and verify the `silver-lantern-film-lab` skill across T3 Code discovery locations."""

from __future__ import annotations

import argparse
import json
import os
import shutil
from pathlib import Path
from typing import List


SKILL_NAME = "silver-lantern-film-lab"
IGNORE_PATTERNS = ("__pycache__", ".pytest_cache", "*.pyc", "demo_outputs", ".venv")


def default_targets() -> List[Path]:
    home = Path.home()
    return [
        home / ".gemini" / "config" / "skills" / SKILL_NAME,
        home / ".agents" / "skills" / SKILL_NAME,
        home / ".claude" / "skills" / SKILL_NAME,
        home / ".codex" / "skills" / SKILL_NAME,
    ]


def sync_skill(source_dir: Path, targets: List[Path], *, dry_run: bool = False) -> dict:
    source_dir = source_dir.resolve()
    if not (source_dir / "SKILL.md").is_file():
        raise FileNotFoundError(f"Source skill directory missing SKILL.md: {source_dir}")

    results = []
    for dst in targets:
        parent = dst.parent
        entry = {"target": str(dst), "parent_exists": parent.exists(), "status": "skipped"}
        if not parent.exists():
            entry["status"] = "parent_missing_skipped"
            results.append(entry)
            continue
        if dst.resolve() == source_dir:
            entry["status"] = "source_itself"
            results.append(entry)
            continue
        if dry_run:
            entry["status"] = "would_install"
            results.append(entry)
            continue
        if dst.exists():
            shutil.rmtree(dst)
        shutil.copytree(
            source_dir,
            dst,
            ignore=shutil.ignore_patterns(*IGNORE_PATTERNS),
        )
        entry["status"] = "installed"
        entry["skill_md_present"] = (dst / "SKILL.md").is_file()
        entry["cli_present"] = (dst / "scripts" / "film_lab_cli.py").is_file()
        results.append(entry)
    return {"source": str(source_dir), "targets": results}


def main() -> int:
    parser = argparse.ArgumentParser(description="Install silver-lantern-film-lab skill for T3 Code agents.")
    parser.add_argument(
        "--source",
        default=str(Path(__file__).resolve().parent.parent),
        help="Path to the skill root directory containing SKILL.md.",
    )
    parser.add_argument("--dry-run", action="store_true", help="Report planned targets without copying.")
    args = parser.parse_args()
    out = sync_skill(Path(args.source), default_targets(), dry_run=args.dry_run)
    print(json.dumps(out, indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
