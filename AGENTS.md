# Gearbox6 OS — Agent Engineering Manual (`AGENTS.md`)

> Single source of truth for all coding agents (Antigravity, Codex, Claude Code) working on **Gearbox6 OS** — a bare-metal C++20 hybrid microkernel for **LilyGO T-Deck Plus (ESP32-S3)**.

---

## 1. Executable Commands (Run First)

```bash
# 1. Start every session by inspecting state, git history, and next unblocked task
./scripts/init.sh

# 2. Mandatory verification gate (static architectural invariants + host ASan/UBSan tests + gbx_sim + optional ESP32-S3 build)
./scripts/verify.sh

# 3. Strict verification mode (adds --strict invariants + full 420+ header syntax check + auto-linter suite)
./scripts/verify.sh --strict

# 4. Auto-linter suite (check_invariants + lint_embedded + clang-format + clang-tidy + cppcheck)
./scripts/lint.sh
./scripts/lint.sh --fix
./scripts/lint.sh --strict

# 5. Isolated parallel agent worktrees (for distributed multi-agent coding)
./scripts/worktree.sh create <feature-id>
./scripts/worktree.sh list
./scripts/worktree.sh clean <feature-id>
```

---

## 2. Project Source of Truth (Read On Demand — Do Not Bulk-Dump)

- Product requirements & feature scope: [PRODUCT_VISION.md](PRODUCT_VISION.md)
- Bare-metal C++20 kernel & system architecture: [ARCHITECTURE.md](ARCHITECTURE.md)
- 4-layer library & API architecture: [docs/LIBRARY_ARCHITECTURE.md](docs/LIBRARY_ARCHITECTURE.md)
- Visual design system & UI mockups (owned by Codex `gpt-6.3-astra`): [design/DESIGN_SYSTEM.md](design/DESIGN_SYSTEM.md)
- Structured feature state (Default-FAIL): [state/feature_list.json](state/feature_list.json)
- Append-only shift handoff log: [state/progress.log](state/progress.log)
- Feature design specs (Spec-Driven Handover): [plans/README.md](plans/README.md)
- Full agentic harness methodology: [docs/AGENTIC_PRACTICES.md](docs/AGENTIC_PRACTICES.md)

---

## 3. Three-Tier Boundaries

### ALWAYS
- **C++20 embedded subset:** compile all C++ with `-std=c++20 -fno-exceptions -fno-rtti -Wall -Wextra -Werror -Wpedantic -Wshadow` (and C2x ABI headers with `-std=c2x -Wall -Wextra -Werror -Wpedantic`).
- **4-layer PascalCase architecture & naming:** keep strict one-way dependencies (`Layer 1 → Layer 2 → Layer 3 → Layer 4`) and avoid compound `*And*` (`[a-z0-9]And[A-Z]`) filenames, directories, or identifiers everywhere.
- **Single-feature discipline:** implement **one** atomic feature from `state/feature_list.json` per session, strictly following its approved spec in `plans/<feature-id>-spec.md`.
- **Mandatory strict style & modularity gate:** run `./scripts/lint.sh --strict` before any subagent returns or any commit lands. New `.hpp`/`.cpp` files must stay `<= 350` lines (`Tests/*.cpp` `<= 450`), functions `<= 80` lines, Allman 4-space `.clang-format`, `PascalCase` methods, `m_camelCase` members, and reuse `Libraries/Foundation/` codecs instead of duplicating helpers.
- **Host-first verification:** every kernel, VFS, IPC, ABI, API, service, and app logic module must be testable on Linux Host with **ASan + UBSan** (`CMakePresets.json` `host-debug` + `gbx_sim --headless --smoke-test`) before hardware flashing.
- **Deterministic memory:** World0 SRAM uses static pools / slab allocators (`Libraries/MemoryManagement/`) only (zero unbounded heap, zero `std::vector`/`std::string`/`std::map`/`std::function`). World1 uses per-app TLSF arenas in PSRAM with `manifest.json` quotas.
- **Keep memory external:** commit small, passing increments to Git and append a concise handoff entry to `state/progress.log` before ending a session.

### ASK FIRST
- Changing the frozen `World1 ↔ World0` **C2x Kernel ABI** (`Kernel/Abi/`) or `manifest.json` capability schema.
- Changing the 16 MB Internal Flash partition map (`Bootloader/include/gbx/Bootloader/BootPartitionTable.hpp`) or 64 KB External Memory MMU layout.
- Adding any external third-party library or C/C++ dependency.
- Modifying `PRODUCT_VISION.md` or `ARCHITECTURE.md`.

### NEVER
- **NEVER** introduce `FreeRTOS`, `ESP-IDF` OS runtime, `NuttX`, `Zephyr`, or `esp_elf`. Only low-level Espressif `soc`/`hal` register headers and the minimal `wifi_osi_funcs_t` radio-blob shim are allowed.
- **NEVER** use C++ exceptions (`try`/`catch`/`throw`), RTTI (`dynamic_cast`/`typeid`), or heap-allocating STL containers (`std::vector`, `std::string`, `std::shared_ptr`, `std::map`, `std::unordered_map`, `std::function`).
- **NEVER** bypass the 4-layer boundary: `Api/`, `Environment/`, and `Applications/` MUST NEVER include `Kernel/*`, `Hardware/*`, `Devices/*`, or `Bootloader/*` directly (enforced by CMake target visibility and `scripts/check_invariants.py`).
- **NEVER** leak OS/app domain concepts (e.g., Telegram, Meshtastic, MeshCore, Nokia profiles, TOTP, KeePass) into Layer 1 (`Libraries/`, `Hardware/`, `Devices/`, `Bootloader/`, `Kernel/`).
- **NEVER** modify UX/UI specs in `design/DESIGN_SYSTEM.md` or `design/mockups.html` unless explicitly running the Codex UI handoff workflow (`.agents/skills/gearbox-codex-ui-handoff/SKILL.md`).
- **NEVER** flip `"passes": true` in `state/feature_list.json` without passing `./scripts/verify.sh --strict` and an independent Evaluator verdict.
- **NEVER** commit secrets, API keys, private keys, or `.env` files.

---

## 4. Distributed 4-Layer Codebase Ownership Map

Parallel agents work in **disjoint module boundaries** via Git worktrees. Cross-layer communication happens strictly through frozen public contracts in `Kernel/Abi/`, `Hardware/Abstract/`, and `Api/`.

| Layer | Directory | CMake Target(s) | Privilege / Target | Ownership & Isolation Rule |
|---|---|---|---|---|
| **L1** | `Libraries/` | `GbxFoundation`, `GbxCoroutines`, `GbxMemoryManagement` | Shared freestanding (World0 + World1) | Zero OS/app concepts, zero implicit heap |
| **L1** | `Bootloader/` | `GbxBootloader` | ESP32-S3 Flash (World0) | 16 MB Flash partition table, A/B OTA metadata, Recovery entry |
| **L1** | `Hardware/` | `GbxHardwareAbstract`, `GbxHardwareControllers`, `GbxHardwareRealizations` | World0 (Portable + ESP32-S3) | 3-tier `Abstract → Controllers → Realizations`; zero OS/app concepts |
| **L1** | `Devices/` | `GbxDevicesInterfaces`, `GbxDeviceHostSimulator`, `GbxDeviceLilygoTDeckPlus`, `GbxDeviceLilygoTDeckStandard` | World0 Board Assemblies | Composes `IArchitectureRealization` + `HardwareInventory` |
| **L1** | `Kernel/Abi/` | `GbxKernelAbi` | Frozen C2x `World1↔World0` ABI | **Contract-first.** Strictly C2x POD headers + layout `static_assert`s |
| **L1** | `Kernel/` | `GbxKernelArchitecture`, `GbxKernelMemory`, `GbxKernelProcess`, `GbxKernelImageLoader`, `GbxKernelMessaging`, `GbxKernelVfs`, `GbxKernelCore` | World0 (Host + ESP32-S3) | Hardware-independent core logic; pure ISA vs SoC split under `Kernel/Architecture/` |
| **L2** | `Api/` | 15 kits: `GbxApiSystem`, `GbxApiIpc`, `GbxApiStorage`, `GbxApiGraphics`, `GbxApiInput`, `GbxApiUserInterface`, `GbxApiApplication`, `GbxApiPower`, `GbxApiMeshRadio`, `GbxApiNavigation`, `GbxApiNetworking`, `GbxApiSecurity`, `GbxApiMedia`, `GbxApiHardwareIo`, `GbxApiCompanion` | World1 Public C++20 SDK | Links ONLY `GbxFoundation`, `GbxCoroutines`, and lower-level `GbxApi*`; zero `Kernel/`/`Hardware/`/`Devices/` includes |
| **L3** | `Environment/` | `GbxEnvironment` (14 isolated World1 daemons) | World1 Daemons | Uses `Api/` + `Libraries/{Foundation,Coroutines}` only |
| **L4** | `Applications/` | `GbxApplications` (`Launcher`, `Terminal`, `MeshCommunicator`, `TelegramCommunicator`) | World1 `.gbx` Apps | Self-contained `.gbx` apps; uses `Api/` + `Libraries/{Foundation,Coroutines}` only |
| **Sim** | `Simulator/` | `GbxHostSystemRuntime`, `gbx_sim` | Host Linux (SDL2 / `--headless`) | Host runtime shim & 320×240 simulator harness |
| **Srv** | `CompanionBridge/` | External Go/Rust service | Server (Linux/Docker) | Self-hosted `gearbox-bridge` matching `Api/Companion/*` |
| **Test** | `Tests/` | `TestFoundationCore`, `TestCoroutinesMemory`, `TestKernelInvariants`, `TestApiLayers` | Host Linux (ASan + UBSan) | CTest suite + `--headless --smoke-test` verification |

---

## 5. Multi-Agent Workflow & Skills (Progressive Disclosure)

Activate specialized skills in `.agents/skills/` only when performing that role:
1. **Plan & Slice:** `.agents/skills/gearbox-architect/SKILL.md` → writes `plans/<id>-spec.md` and freezes `Kernel/Abi/` & `Api/` contracts.
2. **Implement (Generator):** `.agents/skills/gearbox-implementer/SKILL.md` → implements one feature in a clean session/worktree and runs `./scripts/verify.sh`.
3. **Evaluate (Independent Verifier):** `.agents/skills/gearbox-evaluator/SKILL.md` → clean-context adversarial review + `./scripts/verify.sh --strict` before setting `"passes": true`.
4. **Parallel Fan-Out:** `.agents/skills/gearbox-parallel-swarm/SKILL.md` → coordinates concurrent worktrees & merge gates.
5. **UI Handoff to Codex:** `.agents/skills/gearbox-codex-ui-handoff/SKILL.md` → delegates visual/UX work to Codex (`gpt-6.3-astra`).
6. **Code Style & Embedded Review:** `.agents/skills/gearbox-code-style-review/SKILL.md` → Gemini Helium stylistic + production-embedded audit backed by `./scripts/lint.sh`.
