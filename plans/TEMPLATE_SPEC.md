# Spec: `<FEATURE_ID>` — `<Feature Title>`

- **Status:** `draft | approved | implemented | verified`
- **Owner Module(s):** e.g. `kernel/sched/`, `abi/`
- **Allowed Write Paths:** (exact list of directories/files this implementer may touch)
- **Dependencies:** `<IDs from state/feature_list.json>`
- **Privilege Domain:** `World0 (Kernel) | World1 (Service) | World1 (App .gbx) | Host Sim | Bridge`

---

## 1. Objective & Scope
Short, concrete description of what this feature delivers and what is explicitly **out of scope**.

## 2. Public Interfaces & Contracts (`abi/` / `hal/include/`)
Exact C++20 signatures, structs, error codes, IPC topics, VFS paths, or Capabilities required.
(Must be frozen before parallel workers begin.)

## 3. Resource & Safety Budgets (ESP32-S3)
- **Internal SRAM budget:** `<bytes>` (static/slab only; zero dynamic heap)
- **PSRAM budget / quota:** `<bytes>` (per-app TLSF quota if World1)
- **Core affinity:** `Core 0 | Core 1 | Both`
- **Failure & isolation behavior:** What happens on OOM, timeout, invalid input, or World1 fault?

## 4. Implementation Plan (File-by-File)
1. `path/to/file.hpp` — ...
2. `path/to/file.cpp` — ...
3. `tests/path/to/test.cpp` — ...

## 5. Verification & Acceptance Criteria (Default-FAIL)
Every checkbox must be proven by automated tests or reproducible commands:
- [ ] Builds cleanly on Host (`cmake --build build-host`) with `-Werror`
- [ ] Passes ASan + UBSan unit/integration tests (`./scripts/verify.sh --strict`)
- [ ] Passes static architectural invariants (`scripts/check_invariants.py`)
- [ ] Feature-specific behavioral assertions:
  - [ ] ...
  - [ ] ...
