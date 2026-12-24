# M1-01 — Kernel Memory Management (Modular TLSF & Per-Owner Arenas)

## Scope
Deterministic, zero-heap bare-metal memory allocation across World0 and World1:

- **TLSF Decomposition (`Libraries/MemoryManagement/`):** Split legacy 630-line `TlsfAllocator.cpp` into focused single-responsibility modules (preserving frozen `TlsfAllocator.hpp` contract):
  - `TlsfBitMath.hpp` — alignment arithmetic, power-of-two checks, FL/SL mapping insert & search.
  - `TlsfBlockHeader.hpp` — reusable free-list insertion/removal and integrity verification helpers (eliminating duplicate lambdas).
  - `TlsfSplitOps.hpp` — over-alignment prefix and trailing remainder block splitting helpers.
  - `TlsfAllocator.cpp` (`<= 280` lines) — thread-safe `O(1)` TLSF orchestrator removed from `scripts/lint_legacy_baseline.json`.
- **Kernel Quota & Arena Pool (`Kernel/MemoryManagement/`):**
  - `MemoryQuotaTracker.{hpp,cpp}` — hard/soft byte quotas, high-watermark, and pressure-level classification.
  - `AppPsramArena.{hpp,cpp}` — owner-isolated TLSF arena with hard quota enforcement and `O(1)` teardown + optional zeroization on exit/fault.
  - `ArenaManager.{hpp,cpp}` — static pool of bounded arenas (`kMaxArenas = 16`), strict owner isolation, and bulk reclamation.

## Style & Modularity Constraints
- Every file `<= 280` lines (`Tests/TestKernelMemory.cpp` `<= 350` lines), every function `<= 80` lines.
- Allman 4-space `.clang-format`, `PascalCase` types/methods, `m_camelCase` members, `[[nodiscard]]` on all `Status`/`Expected`/query methods.
- Freestanding C++20 (`-ffreestanding -fno-exceptions -fno-rtti`); zero host-only std headers; zero OS/app domain concepts in Layer 1.

## Verification
- `TestKernelMemory` under ASan+UBSan verifies SRAM `SlabCache`, `TlsfAllocator` alignment/split/coalesce/quota/double-free/integrity, `MemoryQuotaTracker`, `AppPsramArena`, `ArenaManager` isolation + `O(1)` crash teardown, and a deterministic 1,200-operation fuzz loop.
- `./scripts/verify.sh --strict` and Helium `gearbox-code-style-review` pass with 0 findings.
