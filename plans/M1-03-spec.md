# M1-03 — Hybrid IPC Message Bus & Plan 9-Style Lightweight VFS

## Scope
Deterministic, zero-heap World0 Kernel IPC and Plan 9-style VFS routing layer across 6 focused modules:

- **Messaging (`Kernel/Messaging/`):**
  - `CapabilityScopeMatcher.{hpp,cpp}` — segment-boundary prefix matching, capability bitmask & scope access verification, and numeric `GbxSecurityDomainId` isolation.
  - `PubSubBroker.{hpp,cpp}` — bounded typed pub/sub topics backed by static `gbx::memory::SlabCache` payload blocks (ref-counted fan-out) plus zero-copy external PSRAM descriptors, CRC-32 checksums (`gbx::foundation::Crc32`), and backpressure/drop telemetry.
  - `RpcChannelBroker.{hpp,cpp}` — endpoint registration, generation-tagged request/reply correlation, deadline expiry, and peer-close cleanup.
- **Virtual File System (`Kernel/VirtualFileSystem/`):**
  - `PathNormalizer.{hpp,cpp}` — UTF-8 validated canonicalization of `/./`, `/../`, duplicate/trailing slashes with strict rejection of traversal past root and oversized paths.
  - `MountTable.{hpp,cpp}` — longest-prefix mount registry (supporting `/sd`, `/flash`, `/dev`, `/sys`, `/srv`), read-only mount flags, capability masks, domain isolation, and `IVfsMountBackend` interface.
  - `VfsRouter.{hpp,cpp}` — capability-checked `Open`/`Close`/`Read`/`Write`/`Stat`/`Unlink` dispatcher with generation-tagged open descriptors, owner enforcement, and read-only mount guards.

## SRAM & Modularity Constraints
- Static fixed-capacity pools only; zero dynamic heap allocation, zero exceptions/RTTI, zero host-only std headers (`<chrono>`, `<iostream>`, `<thread>`, etc.).
- Every `.hpp`/`.cpp` file `<= 320` lines (`Tests/TestKernelIpcVfs.cpp` `<= 420` lines); every function body `<= 75` lines.
- Allman 4-space `.clang-format`, `PascalCase` types/methods, `m_camelCase` members, `kPascalCase` constants, `[[nodiscard]]` on all `Status`/`Expected`/query methods.
- Strict Layer-1 isolation: zero OS/application domain concepts in `Kernel/`.

## Verification
- Standalone ASan+UBSan compile and run of `Tests/TestKernelIpcVfs.cpp` covering capability scope/domain checks, pub/sub slab fan-out & zero-copy descriptors, backpressure drop stats, RPC correlation/timeout/peer-close, path normalization/traversal rejection, longest-prefix mount routing, read-only guards, and VFS descriptor ownership.
- `python3 scripts/check_invariants.py --strict` and `python3 scripts/lint_embedded.py --strict` pass with 0 issues.
