# Gearbox6 OS — 4-Layer Modular Library Architecture

> Unified naming standard: full, clear PascalCase directory and type names (no opaque POSIX abbreviations, no `*And*` compound names). Strict one-way dependency DAG enforced by both CMake target visibility (`CMakeLists.txt`) and `scripts/check_invariants.py --strict`.

---

## 1. Strict 4-Layer Architectural Hierarchy

```text
  Layer 4: Applications/       (World1 dynamic .gbx apps: Launcher, Terminal, MeshCommunicator, TelegramCommunicator)
               │  uses Api/* + Libraries/{Foundation,Coroutines} only
               ▼
  Layer 3: Environment/        (14 isolated World1 system daemons: InitSupervisor .. StorageMountService)
               │  uses Api/* + Libraries/{Foundation,Coroutines} only
               ▼
  Layer 2: Api/                (15 World1 public C++20 RAII + Coroutines SDK kits)
               │  binary syscall & handle boundary (zero Kernel/Hardware/Devices includes!)
               ▼
  Layer 1: Kernel/ + Kernel/Abi/ + Bootloader/ + Hardware/ + Devices/ + Libraries/
           (World0 bare-metal hybrid microkernel, frozen C2x ABI, 3-tier Hardware drivers, freestanding libs)
```

### Enforced Invariants (`scripts/check_invariants.py --strict`)
1. **Layer 1 Purity (`Libraries/`, `Hardware/`, `Devices/`, `Bootloader/`, `Kernel/`):** zero OS/app domain leakage (no Telegram, Meshtastic, MeshCore, Nokia profile, TOTP, or KeePass concepts).
2. **Hard World0/World1 Boundary:** `Api/`, `Environment/`, and `Applications/` NEVER include `Kernel/*`, `Hardware/*`, `Devices/*`, or `Bootloader/*`.
3. **Zero Implicit Heap / Zero Exceptions / Zero RTTI:** compiled with `-std=c++20 -fno-exceptions -fno-rtti -Wall -Wextra -Werror -Wpedantic -Wshadow`; zero `std::vector`, `std::string`, `std::shared_ptr`, `std::map`, `std::unordered_map`, `std::function`.
4. **Frozen C2x Kernel ABI (`Kernel/Abi/`):** 41 pure C2x POD headers verified with `-std=c2x` and C++20 `static_assert` size/alignment checks.

---

## 2. Layer 1 — Freestanding Libraries, Bootloader, Hardware, Devices & Kernel

### Freestanding Shared Libraries (`Libraries/`)
| Directory | CMake Target | Responsibility |
|---|---|---|
| `Libraries/Foundation/` | `GbxFoundation` (`STATIC`) | Freestanding STL replacement: `Status`, `Expected`, `Optional`, `Flags`, `StrongId`, `Time`/`Duration`/`Deadline`, `StaticString`, `FixedVector`, `FixedHashMap`, `IntrusiveList`, `IntrusiveRedBlackTree`, `BitSet`, `LockFreeRingBuffer`, `Synchronization`, `ReferenceCounted`, `ScatterBuffer`, `CheckedMath`, `Utf8`, `PathView`, `ByteOrder`, `Crc32`, `ScopeGuard`, `Logging`, `PlatformFoundationRuntime.cpp`. |
| `Libraries/Coroutines/` | `GbxCoroutines` (`INTERFACE`) | Stackless C++20 coroutines with deterministic `CoroutineFramePool`, `Task<T>`, `AsyncMutex`, `AsyncChannel`, `Executor`, `WhenAny`, `CancellationToken`. |
| `Libraries/MemoryManagement/` | `GbxMemoryManagement` (`STATIC`) | `PhysicalFrameAllocator` (64 KB frames), `SlabCache` / `KernelObjectPool`, O(1) `TlsfAllocator` (`TlsfAllocator.cpp`) with hard manifest quota and `verify_integrity()`. |

### Bootloader (`Bootloader/`)
| Directory | CMake Target | Responsibility |
|---|---|---|
| `Bootloader/` | `GbxBootloader` | 16 MB ESP32-S3 Internal Flash partition table (`BootPartitionTable.hpp`: `Bootloader`, `PartitionTableMeta`, `KernelSlotA`, `KernelSlotB`, `Recovery`, `LittleFsConfig`, `FlashXipCache` ~8.875 MB) and CRC32-protected 128-byte `BootOtaMetadata` with A/B trial rollback. |

### 3-Tier Hardware Model (`Hardware/`) & Board Assemblies (`Devices/`)
- `Hardware/Abstract/` (`GbxHardwareAbstract`) — pure virtual device-class and bus contracts (`IDisplayDevice`, `ILoraTransceiver`, `IKeyboardDevice`, `ITrackballDevice`, `ITouchPanelDevice`, `IBlockStorageDevice`, `IAudioOutputDevice`, `IGnssReceiver`, `IBatteryFuelGauge`, SPI/I2C/UART buses).
- `Hardware/Controllers/` (`GbxHardwareControllers`) — chip-level register/protocol drivers (`St7789DisplayController`, `Sx126xLoraController`, `Gt911TouchController`, `SdSpiBlockController`, `UbloxGnssController`, etc.).
- `Hardware/Realizations/` (`GbxHardwareRealizations`) — concrete physical modules/panels wiring controllers to abstract interfaces (`Ips28_320x240_St7789Display`, `Sx1262TcxoRfModule`, `Gt911Landscape320x240Touch`, `HostVirtualPeripherals`).
- `Devices/{Interfaces,HostSimulatorDevice,LilygoTDeckPlus,LilygoTDeckStandard}/` (`GbxDevicesInterfaces`, `GbxDeviceHostSimulator`, `GbxDeviceLilygoTDeckPlus`, `GbxDeviceLilygoTDeckStandard`) — composes `IArchitectureRealization` + typed `HardwareInventory` with zero `#ifdef BOARD` in Kernel/VFS.

### Frozen Kernel ABI (`Kernel/Abi/`) & World0 Microkernel (`Kernel/`)
- `Kernel/Abi/{Core,BinaryFormat,MemoryManagement,Messaging,ProcessManagement,VirtualFileSystem}/` (`GbxKernelAbi`) — 41 C2x POD headers: generation-tagged 32-bit `GbxHandle` + rights attenuation, unified `GbxWaitEvent`/`WaitSet`, `VirtualMemoryObject`, QNX `Send-Receive-Reply` + `Pulse` + Zircon `Channel`, Plan 9 VFS mount/resource-manager contracts, `.gbx`/`.gbdl` binary formats.
- `Kernel/Architecture/{Interfaces,Isa/{Xtensa,HostCpu},Realizations/{EspressifEsp32S3,HostPosixSoC}}/` (`GbxKernelArchitecture`) — strict ISA vs SoC separation.
- `Kernel/MemoryManagement/` (`GbxKernelMemory`) — `VirtualMemoryObject`, `AddressSpace`, `FlashXipCache`.
- `Kernel/ProcessManagement/` (`GbxKernelProcess`) — `KernelObject`, `HandleTable`, `Job`, `Process`, `Thread`, `PriorityInheritanceMutex`, `Scheduler`.
- `Kernel/ImageLoader/` (`GbxKernelImageLoader`) — `.gbx` / `.gbdl` ELF32 loader over `IBinaryRelocator`.
- `Kernel/Messaging/` (`GbxKernelMessaging`) — QNX `Send-Receive-Reply` + PI, `Pulse`, `Channel`, `WaitSet`, `BootstrapEndpointTable`.
- `Kernel/VirtualFileSystem/` (`GbxKernelVfs`) — `Superblock`, `MountNamespace` (Plan 9 union binding + numeric `GbxSecurityDomainId` rules), `VirtualNode`, `DirectoryEntryCache` (with `media_generation` invalidation), `OpenFileDescription`, `BlockBufferCache`, `ResourceManagerBridge`.
- `Kernel/Core/` (`GbxKernelCore`) — World0 kernel assembly and `GbxSystemCallTableV1` dispatch.

---

## 3. Layer 2 — World1 Public C++20 SDK (`Api/` — 15 Kits)

| Kit Directory | CMake Target | Responsibility |
|---|---|---|
| `Api/System/` | `GbxApiSystem` | RAII `DescriptorHandle`, `WaitSet`, `EventLoop`, `SystemClock`, `CivilDateTime`/`TimeZone`, `SharedMemory`, `MemoryMappedRegion`. |
| `Api/Ipc/` | `GbxApiIpc` | `MessageHeader`, `MessageWriter`/`MessageReader` (TLV + CRC32), `Channel`, `RpcClient`/`RpcEndpoint`, `ServiceDirectory`, `EventBus`. |
| `Api/Storage/` | `GbxApiStorage` | `Path`, `File`, `Directory`, `AtomicFileCommitter`, `MemoryMappedFile`, `FileSystemWatcher`, `VolumeManager`. |
| `Api/Graphics/` | `GbxApiGraphics` | `ColorRgb565`, `Point`/`Size`/`Rectangle`, `DirtyRegionBatch`, `Surface`, `BitmapFont`, `TextShaper` (EN+RU), `Painter`, `DisplaySession`. |
| `Api/Input/` | `GbxApiInput` | 35-key T-Deck `KeyboardLayout` (`EnglishQwerty`, `RussianJcuken`, `RussianPhonetic`), `InputMethodEngine` (`Sym+Space`, `woke_from_sleep` guard), `TrackballEvent`, `TouchEvent`, `TapSlopTracker`. |
| `Api/UserInterface/` | `GbxApiUserInterface` | `ThemeTokens` (Night Obsidian Amber / Daylight High-Contrast), `Widget`, `Window`, `SoftKeyBar`, `FocusNavigator`, `ListView`, `ModalDialog`, `ShortcutTable`. |
| `Api/Application/` | `GbxApiApplication` | `ApplicationRuntime`, `NotificationClient`, `SettingsClient`, `InvocationClient`/`InvocationHandler`. |
| `Api/Power/` | `GbxApiPower` | Nokia profiles (`Normal`/`Silent`/`Outdoor`/`Eco`/`Airplane`), `WakeLock`, `SleepObserver`, `BatteryMonitor`, `ChargerMonitor`, `DockStateObserver`. |
| `Api/MeshRadio/` | `GbxApiMeshRadio` | Dual-stack `MeshCore` + `Meshtastic` protocol switch, SX1262 airtime calculator, `RadioRegion` (`EU868`/`RU868`/etc.), `NodeIdentity` TOFU conflict detection, messaging & telemetry subscriptions. |
| `Api/Navigation/` | `GbxApiNavigation` | `GeoCoordinate` (Haversine, `geo:` URI), `WebMercatorProjection` (zoom 0..16), GPX tracks, offline tiles, mesh node pins. |
| `Api/Networking/` | `GbxApiNetworking` | `Ipv4Address`, `Ipv6Address` (`%scope`), `SocketEndpoint`, `TcpStream`, `TlsStream`, `HttpRequest`, `WebSocketWireCodec`, `NtpWireCodec`, `SshClientSession`. |
| `Api/Security/` | `GbxApiSecurity` | `SecureBuffer` (explicit zeroization + constant-time compare), `TotpGenerator` (RFC 4226 / RFC 6238), `Argon2idKeyDeriver`, `KeymasterClient`, `VaultDatabase`. |
| `Api/Media/` | `GbxApiMedia` | Audio playback/capture sessions, codec descriptors (PCM/MP3/Opus/ADPCM). |
| `Api/HardwareIo/` | `GbxApiHardwareIo` | Controlled user-space GPIO/I2C/UART/Backlight/Vibrator access via capabilities. |
| `Api/Companion/` | `GbxApiCompanion` | `BridgeFrameHeader`, `BridgeEndpointConfig`, `BridgeSession`, `OfflineOutboxQueue`, 8 `StreamDomain` codecs for `gearbox-bridge`. |

---

## 4. Layer 3 — Isolated World1 Daemons (`Environment/` — 14 Services)

Aggregated under CMake target `GbxEnvironment` (linking strictly `GbxApi*` + `GbxFoundation` + `GbxCoroutines`):
`InitSupervisor`, `DisplayCompositor`, `InputMethodService`, `StorageMountService`, `NetworkManager`, `MeshRadioService`, `PowerProfileService`, `SecurityVaultService`, `AudioMixerService`, `NavigationService`, `PackageRegistryService`, `SettingsBrokerService`, `NotificationCenterService`, `CompanionSyncService`.

---

## 5. Layer 4 — World1 `.gbx` Applications (`Applications/` — 4 Suites)

Aggregated under CMake target `GbxApplications` (linking strictly `GbxApi*` + `GbxFoundation` + `GbxCoroutines`):
`Launcher`, `Terminal`, `MeshCommunicator`, `TelegramCommunicator`.

---

## 6. Host Simulator, Companion Bridge & Verification Suite

- **`Simulator/`** (`GbxHostSystemRuntime`, `gbx_sim`): Linux Host runtime shim + runnable 320×240 simulator supporting `--headless`, `--smoke-test`, and auto-detected SDL2 window rendering.
- **`CompanionBridge/`**: Self-hosted `gearbox-bridge` companion server documentation & protocol overview (`CompanionBridge/README.md`) aligned with `Api/Companion/*`.
- **`Tests/`**: Host Linux ASan + UBSan CTest suite (`TestFoundationCore`, `TestCoroutinesMemory`, `TestKernelInvariants`, `TestApiLayers`, `SimulatorHeadlessSmoke`).
