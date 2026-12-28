#!/usr/bin/env python3
# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
"""Checks relative Markdown links in README.md and docs/*.md."""
from __future__ import annotations

import re
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
LINK_RE = re.compile(r"\[[^\]]+\]\(([^)#]+)(?:#[^)]*)?\)")


def main() -> int:
    broken = []
    files = [ROOT / "README.md"] + sorted((ROOT / "docs").glob("*.md"))
    for md in files:
        if not md.exists():
            continue
        text = md.read_text(encoding="utf-8", errors="ignore")
        for target in LINK_RE.findall(text):
            if target.startswith(("http://", "https://", "mailto:", "file://")):
                continue
            resolved = (md.parent / target).resolve()
            if not resolved.exists():
                broken.append((str(md.relative_to(ROOT)), target))
    if broken:
        for f, t in broken:
            print(f"[BROKEN] {f} -> {t}")
        return 1
    print(f"[check_links] All links OK across {len(files)} markdown files.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
