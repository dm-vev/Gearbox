---
name: gearbox-code-style-review
description: >-
  Stylistic and production embedded C++20 review skill for Gearbox6 OS.
  Use when auditing C++20 bare-metal code, bootloader, drivers, or tests for
  house style consistency, initialization/lifetime bugs, stack/BSS safety,
  watchdog discipline, error handling, dead code, and automated linter
  compliance (clang-format, clang-tidy, cppcheck, lint_embedded.py).
---

# Gearbox6 Code Style & Production Embedded Review

Complements `gearbox-evaluator` (functional/spec/invariant audit) with a dedicated
**stylistic & production-embedded hardening pass** executed by Gemini Helium
(`Model="Gemini Helium (High)"`) on top of deterministic auto-linters.

---

## 1. Canonical Gearbox6 Bare-Metal C++20 House Style

- **Formatting (`.clang-format`):** Allman braces, 4-space indent, no tabs,
  100-column limit, left-aligned pointers (`const u8* ptr`), `AccessModifierOffset: -4`,
  `SortIncludes: CaseSensitive`, `FixNamespaceComments: true`.
- **Naming:**
  - Types, structs, classes, enums, methods, free functions: `PascalCase`
  - Non-static class data members: `m_camelCase`
  - File-scope mutable/static globals: `g_camelCase`
  - Compile-time constants & enum values: `kPascalCase`
  - Locals & parameters: `camelCase`
  - Scalar aliases (`BootTypes.hpp`): `u8`, `u16`, `u32`, `u64`, `i32`, `usize`
- **No Mixed Style:** Do NOT mix `snake_case` methods or fields inside new C++
  classes. Only frozen C2x ABI / wire-format POD structs (`BootPartitionTable.hpp`,
  `Kernel/Abi/`) and ROM `extern "C"` symbol wrappers (`RomApi.hpp`) keep
  `snake_case` to match binary/vendor contracts.

---

## 2. Nine Production Embedded Hardening Gates

1. **Board & Target Isolation:** Keep board names, hardware labels, PSRAM sizes,
   and watchdog timeouts in `BoardConfig.hpp` / `Devices/`, never hardcoded as
   string literals inside application logic (`RecoveryMain.cpp`, `KernelStubMain.cpp`).
2. **Constructor Init Order & Lifetimes:** Never pass state read from an
   uninitialized member (e.g. `m_security.DeviceSerial()` before `m_security.Init()`)
   into another member's constructor and patch it later with a setter. Pass a
   `const` reference/dependency and read live state after initialization.
3. **No Large Root Objects on Boot Stack:** Bare-metal entrypoints
   (`call_start_cpu0()`) MUST NOT allocate large root app objects on the stack.
   Place them in aligned static `.bss` storage and construct in-place via
   placement `new` after `ZeroBss()` and `RunConstructors()`.
4. **UB-Free `crt0` `.bss` Zeroing & `.init_array`:** Share one `BootStartup.hpp`
   helper across all entrypoints. Convert linker symbols (`&_bss_start`,
   `&_bss_end`, `_init_array_start`, `_init_array_end`) to `uintptr_t` before
   comparing (comparing pointers to distinct extern symbols is UB in C++), write
   via `volatile u32*`, and suppress GCC loop-to-`memset` transformation with
   `__attribute__((noinline, optimize("no-tree-loop-distribute-patterns")))`.
5. **Hardware Watchdog Discipline:** Never disable watchdogs permanently in
   active runtime loops. After early boot handoff, configure the hardware timer
   watchdog (e.g., TIMG0 MWDT) with a bounded timeout, feed it on every superloop
   iteration and inside long Flash erase/write loops, and disable it cleanly only
   in `PowerOff()`.
6. **Mandatory `[[nodiscard]]` & Checked Persistence:** Every `Status`-returning
   API and critical metadata loader/committer MUST carry `[[nodiscard]]`. Never
   silence persistence failures with `(void)m_store.Commit*(...)` and never set
   `valid = true` unless the write actually returned `is_ok()`.
7. **Responsive Superloops & Long I/O:** Inside long loops like
   `ErasePartition()`, feed the watchdog and poll active USB transport so the
   device never hangs in the field or drops the host link.
8. **Zero Dead Reads or Silent Stubs:** Never leave unused reads suppressed by
   `(void)var;` or silent empty `switch` arms. Remove dead reads and log explicit
   `NotSupported` messages for unimplemented UI actions.
9. **Modularity & Anti-God-File Discipline:** Every newly created or decomposed
   `.hpp`/`.cpp` file MUST be `<= 350` lines (`Tests/*.cpp` `<= 450` lines) and
   every function/method body MUST be `<= 80` lines. Keep one primary class or
   responsibility per file, reuse shared `Libraries/Foundation/` codecs (`Crc32`,
   `BinaryWriter`, `BinaryReader`, `AsciiText`, `CheckpointEnvelope`) instead of
   copy-pasting boilerplate, forbid `<chrono>`/`<iostream>`/`<fstream>`/`<thread>`
   in embedded layers, and forbid `trailing_underscore_` members (use `m_camelCase`).
   Legacy files recorded in `scripts/lint_legacy_baseline.json` must never grow.

---

## 3. Automated Linter Gate

Run before and after every stylistic/hardening pass:

```bash
# Read-only check (Bootloader/ + all non-legacy files across the entire repo)
./scripts/lint.sh

# Auto-format in place with .clang-format
./scripts/lint.sh --fix

# Hard gate (mandatory before ANY subagent returns or ANY commit lands)
./scripts/lint.sh --strict
```

Checks executed by `./scripts/lint.sh`:
1. `python3 scripts/check_invariants.py --strict` — 4-layer isolation, zero `*And*`, freestanding C++20 subset.
2. `python3 scripts/lint_embedded.py` — repo-wide bare-metal safety, style & anti-god-file rules (`[GOD-FILE]`, `[GOD-FUNC]`, `[EMBEDDED-STD]`, `[TRAILING-UNDERSCORE]`, `[MIXED-STYLE]`, `[NODISCARD]`, `[DISCARD-STATUS]`, plus bare-metal boot rules).
3. `clang-format` — canonical Allman formatting across `Bootloader/` and all non-legacy files.
4. `clang-tidy` — `bugprone-*`, `cert-*`, `cppcoreguidelines-*`, `misc-*`, `performance-*`, `readability-*`.
5. `cppcheck` — `warning,performance,portability` static analysis.

---

## 4. Gemini Helium Review Protocol

Invoke a fresh reviewer subagent with `Model="Gemini Helium (High)"`:
1. Read this skill and run `./scripts/lint.sh` (read-only).
2. Inspect target files against all 8 Production Embedded Hardening Gates.
3. Return concrete, line-numbered findings grouped under:
   - `[LIFETIME]` — member init order, dangling/uninitialized refs, setter crutches
   - `[STACK/BSS]` — stack-allocated root objects, UB linker pointer arithmetic, duplicate `crt0`
   - `[WDT/IO]` — watchdog config/feed, blocking Flash/USB loops
   - `[ERROR-HANDLING]` — discarded `Status`, unconditional `valid = true`, missing `[[nodiscard]]`
   - `[STYLE]` — Allman/naming violations, mixed `PascalCase`/`snake_case`, hardcoded board strings
   - `[DEAD-CODE]` — dead reads `(void)var;`, silent empty `switch` arms
   - `[LINTER]` — exact output from `lint_embedded.py`, `clang-format`, `clang-tidy`, `cppcheck`
4. Fix all valid findings, then re-run `./scripts/lint.sh --strict` and `./scripts/verify.sh --strict` until both exit `0`.
