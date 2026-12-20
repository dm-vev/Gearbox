#!/usr/bin/env python3
"""Antigravity Stop hook: runs fast invariant check if source files changed."""
from __future__ import annotations

import json
import pathlib
import subprocess
import sys


def main() -> int:
    raw = sys.stdin.read()
    try:
        payload = json.loads(raw) if raw.strip() else {}
    except json.JSONDecodeError:
        print(json.dumps({"decision": "stop"}))
        return 0

    # Prevent infinite continuation loops: only nudge once per turn.
    if payload.get("continuationActive"):
        print(json.dumps({"decision": "stop"}))
        return 0

    if payload.get("terminationReason") != "NO_TOOL_CALL":
        print(json.dumps({"decision": "stop"}))
        return 0

    root = pathlib.Path(__file__).resolve().parent.parent.parent
    checker = root / "scripts" / "check_invariants.py"
    if not checker.exists():
        print(json.dumps({"decision": "stop"}))
        return 0

    res = subprocess.run(
        ["python3", str(checker)],
        cwd=str(root),
        capture_output=True,
        text=True,
        timeout=8,
    )
    if res.returncode != 0:
        msg = (res.stderr or res.stdout).strip()
        print(json.dumps({
            "decision": "continue",
            "reason": f"Gearbox6 static invariant check failed before stopping:\n{msg}\nFix the violation and re-run ./scripts/verify.sh."
        }))
        return 0

    print(json.dumps({"decision": "stop"}))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
