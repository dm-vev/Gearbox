#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT_DIR"

usage() {
  cat <<EOF
Usage:
  ./scripts/worktree.sh create <FEATURE_ID>   Create isolated branch feat/<FEATURE_ID> in .worktrees/<FEATURE_ID>
  ./scripts/worktree.sh list                  List active agent worktrees
  ./scripts/worktree.sh verify <FEATURE_ID>   Run ./scripts/verify.sh --strict inside that worktree
  ./scripts/worktree.sh clean <FEATURE_ID>    Remove worktree (fails if uncommitted changes exist)
EOF
}

if ! git rev-parse --is-inside-work-tree >/dev/null 2>&1; then
  echo "ERROR: Git repository not initialized." >&2
  exit 1
fi

CMD="${1:-}"
FID="${2:-}"

case "$CMD" in
  create)
    [ -n "$FID" ] || { usage; exit 2; }
    WT_DIR=".worktrees/$FID"
    BRANCH="feat/$FID"
    mkdir -p .worktrees
    if git show-ref --verify --quiet "refs/heads/$BRANCH"; then
      git worktree add "$WT_DIR" "$BRANCH"
    else
      git worktree add -b "$BRANCH" "$WT_DIR"
    fi
    echo "Created isolated worktree: $ROOT_DIR/$WT_DIR (branch: $BRANCH)"
    ;;
  list)
    git worktree list
    ;;
  verify)
    [ -n "$FID" ] || { usage; exit 2; }
    WT_DIR=".worktrees/$FID"
    (cd "$WT_DIR" && ./scripts/verify.sh --strict)
    ;;
  clean)
    [ -n "$FID" ] || { usage; exit 2; }
    WT_DIR=".worktrees/$FID"
    git worktree remove "$WT_DIR"
    echo "Removed worktree: $WT_DIR"
    ;;
  *)
    usage
    exit 2
    ;;
esac
