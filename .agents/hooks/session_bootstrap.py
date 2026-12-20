#!/usr/bin/env python3
"""Antigravity SessionStart hook: injects concise Gearbox6 state reminder."""
from __future__ import annotations

import json
import pathlib
import sys


def main() -> int:
    _ = sys.stdin.read()
    root = pathlib.Path(__file__).resolve().parent.parent.parent
    fl_path = root / "state" / "feature_list.json"

    summary = "Gearbox6 OS harness active. Run ./scripts/init.sh before coding and ./scripts/verify.sh before committing."
    if fl_path.exists():
        try:
            data = json.loads(fl_path.read_text(encoding="utf-8"))
            feats = data.get("features", [])
            passed = {f["id"] for f in feats if f.get("passes") is True}
            next_ready = [
                f["id"]
                for f in feats
                if not f.get("passes") and set(f.get("depends_on", [])).issubset(passed)
            ][:3]
            summary = (
                f"Gearbox6 OS harness active ({len(passed)}/{len(feats)} features verified). "
                f"Next unblocked: {', '.join(next_ready) if next_ready else 'none'}. "
                "Start by running ./scripts/init.sh; follow AGENTS.md boundaries."
            )
        except Exception:
            pass

    out = {
        "injectSteps": [
            {
                "systemMessage": {
                    "systemMessage": summary
                }
            }
        ]
    }
    print(json.dumps(out))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
