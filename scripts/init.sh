#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT_DIR"

echo "=== Gearbox6 OS Session Bootstrap ==="
echo "Workspace: $ROOT_DIR"

if git rev-parse --is-inside-work-tree >/dev/null 2>&1; then
  BRANCH="$(git symbolic-ref --short HEAD 2>/dev/null || git rev-parse --short HEAD 2>/dev/null || echo 'detached')"
  echo "Git branch: $BRANCH"
  DIRTY_COUNT="$(git status --porcelain | wc -l | tr -d ' ')"
  echo "Working tree dirty files: $DIRTY_COUNT"
  echo ""
  echo "--- Recent Git Commits ---"
  git log -n 5 --oneline 2>/dev/null || echo "(no commits yet)"
else
  echo "Git: NOT initialized (run 'git init' before coding)"
fi

echo ""
echo "--- Toolchain Check ---"
for tool in cmake ninja clang++ g++ python3 jq xtensa-esp32s3-elf-g++; do
  if command -v "$tool" >/dev/null 2>&1; then
    printf "  [OK]      %-24s %s\n" "$tool" "$(command -v "$tool")"
  else
    if [ "$tool" = "xtensa-esp32s3-elf-g++" ]; then
      printf "  [OPT]     %-24s (not in PATH; host-only build/tests still work)\n" "$tool"
    else
      printf "  [MISSING] %-24s\n" "$tool"
    fi
  fi
done

echo ""
echo "--- Feature State & Ready Tasks (state/feature_list.json) ---"
python3 - <<'PY'
import json, pathlib

p = pathlib.Path("state/feature_list.json")
if not p.exists():
    print("ERROR: state/feature_list.json missing!")
    raise SystemExit(1)

data = json.loads(p.read_text(encoding="utf-8"))
features = data.get("features", [])
passed = {f["id"] for f in features if f.get("passes") is True}
total = len(features)

print(f"Progress: {len(passed)}/{total} features verified (passes=true)")

ready = []
in_prog = []
for f in features:
    if f.get("passes"):
        continue
    deps = set(f.get("depends_on", []))
    if f.get("status") in ("in_progress", "implemented"):
        in_prog.append(f)
    elif deps.issubset(passed):
        ready.append(f)

if in_prog:
    print("\nActive / Awaiting Evaluator:")
    for f in in_prog:
        print(f"  * {f['id']} [{f['status']}] ({f['owner_module']}) - {f['title']} | spec: {f['spec_path']}")

if ready:
    print("\nNext Unblocked Features (Safe to Plan / Parallelize by disjoint owner_module):")
    for f in ready:
        spec_exists = pathlib.Path(f["spec_path"]).exists()
        spec_tag = "spec READY" if spec_exists else "needs Architect spec"
        print(f"  - {f['id']} ({f['owner_module']}) - {f['title']} [{spec_tag}]")
PY

echo ""
echo "--- Last Handoff Entries (state/progress.log) ---"
if [ -f "state/progress.log" ]; then
  grep -v '^#' state/progress.log | grep -v '^[[:space:]]*$' | tail -n 5 || true
else
  echo "(no progress.log yet)"
fi
echo "====================================="
