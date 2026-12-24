# M2-01 — Custom `.gbx` ELF Loader, 64 KB MMU Hybrid XIP & World0/World1 Isolation + Crash Handler

## Scope
Layer-1 binary verification, ISA-specific relocation, 64 KB External Memory MMU slot caching, World0/World1 call-gate enforcement, and fault-containment minidump serialization with zero dynamic heap allocation:

- **ISA Binary Relocators:**
  - `Kernel/Architecture/Isa/HostCpu/include/gbx/Kernel/Architecture/Isa/HostCpu/HostRelocator.hpp` & `src/HostRelocator.cpp` — implements `IBinaryRelocator` for host x86_64/AArch64 ELF32 relocation entries with overflow-safe bounds checks and strict-aliasing-safe little-endian patching.
  - `Kernel/Architecture/Isa/Xtensa/include/gbx/Kernel/Architecture/Isa/Xtensa/XtensaRelocator.hpp` & `src/XtensaRelocator.cpp` — implements `IBinaryRelocator` for Xtensa LX7 ELF32 relocation codes (`NONE`, `32`, `RTLD`, `GLOB_DAT`, `JMP_SLOT`, `RELATIVE`, `32_PCREL`, `DIFF8/16/32`, `TLS_*`) with overflow-safe bounds checks.
- **ESP32-S3 64 KB External Memory MMU (`Kernel/Architecture/Realizations/EspressifEsp32S3/`):**
  - `HybridXipMmu.{hpp,cpp}` — deterministic 64 KB slot allocator (PSRAM XIP + Flash XIP) with strict W^X enforcement, pin-aware LRU eviction, per-owner reclamation, and 14-bit physical page table word encoding.
- **Portable Image Loader Validators (`Kernel/ImageLoader/`):**
  - `ElfSegmentValidator.{hpp,cpp}` — ELF32 `ET_DYN` header validation, machine match, overflow-safe program/section table bounds, alignment checks, non-overlapping `PT_LOAD` verification, entry-point containment, and strict W^X rejection (including `PT_GNU_STACK`).
  - `PackageVerifier.{hpp,cpp}` — `.gbx` v1 header validation (`GBX_PACKAGE_MAGIC`, version, kernel ABI compatibility, header/payload IEEE CRC-32 via `Foundation/Crc32`, ASCII identifier check via `Foundation/AsciiText`, stack/heap/table limits, and capability mask ceiling enforcement).
- **World0/World1 Call Gate & Crash Handler (`Kernel/Core/`):**
  - `WorldCallGate.{hpp,cpp}` — privilege-level and capability-bit enforcement on `GbxSystemCallFrame`, fault containment with `BinaryWriter` + `Crc32` minidump serialization, matching `BinaryReader` + `Crc32` deserialization, and arena teardown callback without rebooting World0.

## Memory & Footprint Budgets
- **World0 SRAM:** Static fixed arrays only (zero heap allocations). `HybridXipMmu` uses at most `kMaxSlots = 64` fixed slot descriptors (~2.5 KB). `WorldCallGate` holds only compact counter state (`CallGateStats`).
- **World1 PSRAM:** Faulting processes have their arena reclaimed deterministically via the injected teardown callback upon fault containment.
- **Stack Safety:** No large local arrays on kernel call stacks; minidump serialization writes into caller-provided `std::span<std::uint8_t>`.

## Modularity & Style Constraints
- Every `.hpp`/`.cpp` file `<= 320` lines (`Tests/TestImageLoaderIsolation.cpp` `<= 420` lines).
- Every function/method body `<= 75` lines.
- Allman 4-space `.clang-format`, `PascalCase` types/methods, `m_camelCase` members, `kPascalCase` constants, `[[nodiscard]]` on all `Status`/`Expected`/query methods.
- Freestanding C++20 (`-fno-exceptions -fno-rtti`); zero host-only std headers; zero `*And*` identifiers; zero OS/app domain concepts in Layer 1.

## Verification
- `Tests/TestImageLoaderIsolation.cpp` compiled standalone with `-std=c++20 -fno-exceptions -fno-rtti -Wall -Wextra -Werror -Wpedantic -Wshadow -fsanitize=address,undefined` verifies ELF segment validation, W^X rejection, Host/Xtensa relocators, 64 KB MMU LRU & W^X, `.gbx` package CRC-32 & capability ceiling checks, World0/World1 call-gate privilege/capability denial, and World1 fault containment + minidump round-trip.
- `python3 scripts/check_invariants.py --strict` and `python3 scripts/lint_embedded.py --strict` exit `0` with `0` issues.
