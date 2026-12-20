#!/usr/bin/env python3
"""Antigravity PreToolUse hook for run_command: blocks destructive shell actions."""
from __future__ import annotations

import json
import re
import sys

DENY_PATTERNS = [
    (re.compile(r'(^|[;&|]\s*)rm\s+-[a-zA-Z]*r[a-zA-Z]*f[a-zA-Z]*\s+(/|\$HOME|~)(\s|$)'), "Refusing destructive rm -rf on root/home directory."),
    (re.compile(r'\bgit\s+push\b[^\n]*(--force|-f)\b'), "Force-push is blocked by Gearbox6 safety policy."),
    (re.compile(r'\bgit\s+reset\s+--hard\s+HEAD~'), "Hard reset past HEAD requires explicit user approval."),
]


def main() -> int:
    raw = sys.stdin.read()
    try:
        payload = json.loads(raw) if raw.strip() else {}
    except json.JSONDecodeError:
        print(json.dumps({"decision": "allow"}))
        return 0

    args = payload.get("toolCall", {}).get("args", {})
    cmd = args.get("CommandLine", "") or ""

    for rx, reason in DENY_PATTERNS:
        if rx.search(cmd):
            print(json.dumps({"decision": "deny", "reason": reason}))
            return 0

    print(json.dumps({"decision": "allow"}))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
