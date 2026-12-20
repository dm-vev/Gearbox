---
name: gearbox-architect
description: >-
  Planner and Architect role for Gearbox6 OS. Use before implementing any feature
  from state/feature_list.json to write a contract-first design specification in
  plans/<FEATURE_ID>-spec.md, define SRAM/PSRAM budgets, freeze abi/ headers, and
  slice disjoint file ownership for parallel agents.
---

# Gearbox6 Architect (Planner Role)

Follow Anthropic's Planner/Generator separation and Google's Spec-Driven Handover:
**never write implementation code and specification in the same unstructured turn.**

## Procedure

1. Run `./scripts/init.sh` to inspect current repository state, recent commits, and unblocked features.
2. Read the target feature entry in `state/feature_list.json` and only the relevant sections of `ARCHITECTURE.md` and `PRODUCT_VISION.md` (do not bulk-load unrelated docs).
3. Copy `plans/TEMPLATE_SPEC.md` into `plans/<FEATURE_ID>-spec.md` and fill in every section concretely:
   - **Exact Allowed Write Paths** (disjoint from any sibling parallel features).
   - **Frozen Contracts** in `abi/` or `hal/include/` (structs, error codes, capabilities, IPC topics, VFS paths).
   - **ESP32-S3 Memory & Core Budgets** (World0 SRAM static/slab bytes, World1 PSRAM TLSF quota, Core 0 vs Core 1 affinity).
   - **Default-FAIL Acceptance Criteria** (executable commands and behavioral assertions testable on Linux Host under ASan/UBSan).
4. Verify no architectural invariant is violated (no FreeRTOS/ESP-IDF OS, no `esp_elf`, no exceptions/RTTI, strict World0/World1 isolation, no UX/UI edits).
5. If this feature introduces shared `abi/` or `hal/include/` headers needed by multiple parallel workers, make freezing those headers its own small commit before fanning out workers.
6. Update `state/progress.log` with the spec path and next step for `gearbox-implementer`.
