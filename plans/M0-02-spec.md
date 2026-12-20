# Spec: `M0-02` — Frozen 4-Layer Contracts (`Kernel/Abi/`, `Hardware/`, `Api/`) & Module Skeletons

- **Status:** `verified` (signed off by independent `gearbox-evaluator` + 4/4 Principal Critics consensus)
- **Owner Module(s):** `Libraries/`, `Hardware/`, `Devices/`, `Bootloader/`, `Kernel/`, `Api/`, `Environment/`, `Applications/`, `Simulator/`, `CompanionBridge/`, `Tests/`
- **Allowed Write Paths:** `Libraries/`, `Hardware/`, `Devices/`, `Bootloader/`, `Kernel/`, `Api/`, `Environment/`, `Applications/`, `Simulator/`, `CompanionBridge/`, `Tests/`
- **Dependencies:** `M0-01`
- **Privilege Domain:** Frozen 4-Layer Contract Hierarchy (`Layer 1 Kernel/Hardware → Layer 2 Api → Layer 3 Environment → Layer 4 Applications`) + Host Simulator & Test Suite

---

## 1. Objective & Scope
Freeze the complete 4-layer PascalCase contract architecture and compile-verified module skeletons so parallel agents can fan out across disjoint subsystems without interface drift or merge conflicts:
- **Layer 1 (Kernel / Bare-Metal):** `Libraries/{Foundation,Coroutines,MemoryManagement}`, `Bootloader/`, `Hardware/{Abstract,Controllers,Realizations}`, `Devices/{Interfaces,HostSimulatorDevice,LilygoTDeckPlus,LilygoTDeckStandard}`, frozen C2x `Kernel/Abi/{Core,BinaryFormat,MemoryManagement,Messaging,ProcessManagement,VirtualFileSystem}`, and portable `Kernel/{Architecture,MemoryManagement,ProcessManagement,ImageLoader,Messaging,VirtualFileSystem,Core}`.
- **Layer 2 (World1 Public C++20 SDK — 15 `Api/*` kits):** `System`, `Ipc`, `Storage`, `Graphics`, `Input`, `UserInterface`, `Application`, `Power`, `MeshRadio`, `Navigation`, `Networking`, `Security`, `Media`, `HardwareIo`, `Companion`.
- **Layer 3 (World1 Isolated Daemons — 14 `Environment/*` services):** `InitSupervisor`, `DisplayCompositor`, `InputMethodService`, `StorageMountService`, `NetworkManager`, `MeshRadioService`, `PowerProfileService`, `SecurityVaultService`, `AudioMixerService`, `NavigationService`, `PackageRegistryService`, `SettingsBrokerService`, `NotificationCenterService`, `CompanionSyncService`.
- **Layer 4 (World1 `.gbx` Applications — 4 `Applications/*` suites):** `Launcher`, `Terminal`, `MeshCommunicator`, `TelegramCommunicator`.
- **Companion Infrastructure:** `Simulator/` (`HostSimulatorRunner` + `HostSystemRuntime` + `gbx_sim`), `CompanionBridge/README.md`, and `Tests/` ASan+UBSan CTest suite.

Out of scope: ESP32-S3 hardware register bring-up on physical silicon, live SX1262 RF I/O, or modifying Codex-owned `design/DESIGN_SYSTEM.md` / `design/mockups.html`.

## 2. Frozen Contract Guarantees
- Every C2x ABI struct in `Kernel/Abi/` (`41` headers) is standard-layout, fixed-width, trivially copyable, and verified with `static_assert` size/alignment checks across C2x and C++20.
- `Bootloader/include/gbx/Bootloader/BootPartitionTable.hpp` freezes the 16 MB ESP32-S3 Internal Flash layout (`Bootloader`, `PartitionTableMeta`, `KernelSlotA`, `KernelSlotB`, `Recovery`, `LittleFsConfig`, `FlashXipCache` ~8.875 MB) and 128-byte CRC32-protected `BootOtaMetadata` with trial-boot rollback semantics.
- Layer 1 directories (`Libraries/`, `Hardware/`, `Devices/`, `Bootloader/`, `Kernel/`) contain zero OS/app domain leakage (enforced by `scripts/check_invariants.py --strict`).
- Layers 2–4 (`Api/`, `Environment/`, `Applications/`) contain zero direct includes of `Kernel/*`, `Hardware/*`, `Devices/*`, or `Bootloader/*`.
- Zero heap-allocating STL (`std::vector`, `std::string`, `std::shared_ptr`, `std::map`, `std::unordered_map`, `std::function`), zero exceptions, zero RTTI, and zero `*And*` identifiers anywhere.

## 3. Host Simulator & ASan/UBSan Verification Suite
- `Simulator/include/gbx/Simulator/HostSimulatorRunner.hpp` + `Simulator/src/SimulatorMain.cpp`: `gbx_sim` supporting `--headless`, `--smoke-test`, and optional SDL2 320×240 RGB565 window, exercising `TlsfAllocator`, `SlabCache`, `PhysicalFrameAllocator`, `Api/Graphics/Painter`, `Api/UserInterface/{Window,ThemeTokens,FocusNavigator,ListView}`, `Api/Input/InputMethodEngine` (`EN`/`RU`), and `Api/MeshRadio` (`MeshCore`/`Meshtastic`).
- `Tests/TestFoundationCore.cpp`: `Status`/`Expected`, `StaticString`, `FixedVector`, `FixedHashMap`, `IntrusiveList`, `IntrusiveRedBlackTree`, `LockFreeRingBuffer`, `CheckedMath`, `Utf8` (EN+RU), `PathView`.
- `Tests/TestCoroutinesMemory.cpp`: `CoroutineFramePool`, `Task<T>`, `AsyncMutex`, `AsyncChannel`, `PhysicalFrameAllocator`, `SlabCache`, `KernelObjectPool`, `TlsfAllocator` O(1) alloc/free/coalesce/quota exhaustion.
- `Tests/TestKernelInvariants.cpp`: `Kernel/Abi/*` layout checks, `DirectoryEntryCache` + `media_generation` invalidation, `MountNamespace` Plan 9 union binding + numeric `GbxSecurityDomainId` rules, `BootstrapEndpointTable`, `BootPartitionTable` A/B OTA rollback.
- `Tests/TestApiLayers.cpp`: exercises all core `Api/*` kits + includes all 14 `Environment/*` and all 4 `Applications/*` headers to verify combined multi-header compilation and linkability under ASan + UBSan.

## 4. Verification & Acceptance Criteria (Default-FAIL until Evaluator Sign-Off)
- [x] All 420+ C++20 headers and 41 C2x ABI headers pass `./scripts/verify_headers.sh`.
- [x] Zero architectural violations in `python3 scripts/check_invariants.py --strict`.
- [x] `gbx_sim --headless --smoke-test` exits `0` under ASan + UBSan.
- [x] 100% of CTest targets pass via `./scripts/verify.sh --strict`.
