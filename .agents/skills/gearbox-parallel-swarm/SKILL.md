---
name: gearbox-parallel-swarm
description: >-
  Distributed Fan-Out / Gather coordinator for Gearbox6 OS. Use when running
  multiple independent features in parallel across isolated Git worktrees without
  merge conflicts or context pollution.
---

# Gearbox6 Parallel Swarm Coordinator

Implements Google ADK's Graph Fan-Out/Gather pattern + Anthropic's Orchestrator-Subagent isolation using Git worktrees.

## Pre-Flight (Mandatory Before Fan-Out)

1. Run `./scripts/init.sh` and inspect `state/feature_list.json` dependency graph (`depends_on`).
2. **Contract Freeze:** If any target features share interfaces in `abi/` or `hal/include/`, complete and merge the contract feature (e.g., `M0-02`) to `main` FIRST. Never let two parallel workers edit `abi/` simultaneously.
3. **Disjoint Ownership Check:** Verify every parallel feature has a distinct `owner_module` and non-overlapping `Allowed Write Paths` in its `plans/<id>-spec.md`:
   - Safe parallel pairs examples:
     - `M0-03 (sim/)` || `M0-04 (bootloader/)`
     - `M1-01 (kernel/mm/)` || `M0-03 (sim/)` || `M3-03 (bridge/)`
     - `M3-01 (kernel/net+crypto)` || `M3-02 (services/meshd)` || `M3-03 (bridge/)`

## Fan-Out Execution

1. Create isolated worktrees (one per feature):
   ```bash
   ./scripts/worktree.sh create <FEATURE_A>
   ./scripts/worktree.sh create <FEATURE_B>
   ```
2. Spawn one independent `gearbox-implementer` subagent per worktree (passing its exact worktree path and `plans/<id>-spec.md`).
3. Wait reactively for completion notifications (do not poll).

## Independent Verification & Gather (Merge Gate)

1. For each completed worktree, spawn a **separate** `gearbox-evaluator` subagent in a clean context window targeting that worktree.
2. Merge passing branches sequentially into `main` (never bulk-merge blindly):
   - Rebase branch onto latest `main`.
   - Re-run `./scripts/verify.sh --strict` after each merge to catch cross-module integration regressions.
   - Update `state/feature_list.json` (`passes: true`) and `state/progress.log`.
   - Clean up merged worktree: `./scripts/worktree.sh clean <FEATURE_ID>`.
3. If any branch fails verification or breaks `main`, revert immediately (`git merge --abort` / reset failed merge) and loop the defect list back to its Implementer.
