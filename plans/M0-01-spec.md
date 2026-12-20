# Spec: `M0-01` — CMake + Ninja Dual-Target Build System (Host Linux + ESP32-S3)

- **Status:** `verified` (signed off by independent `gearbox-evaluator`)
- **Owner Module(s):** `build` (`CMakeLists.txt`, `CMakePresets.json`, `cmake/esp32s3-toolchain.cmake`, `scripts/verify.sh`)
- **Allowed Write Paths:** `CMakeLists.txt`, `cmake/`, `CMakePresets.json`, `scripts/verify.sh`
- **Dependencies:** none
- **Privilege Domain:** Build Infrastructure (Host Linux + ESP32-S3 cross-compile)

---

## 1. Objective & Scope
Provide a pure **CMake + Ninja** build system (zero PlatformIO / `idf.py` / FreeRTOS / ESP-IDF OS runtime) supporting:
1. `GEARBOX_TARGET=host` (Linux x86_64/arm64, C++20 embedded subset `-std=c++20 -fno-exceptions -fno-rtti -Wall -Wextra -Werror -Wpedantic -Wshadow`, ASan+UBSan enabled whenever `GEARBOX_ENABLE_SANITIZERS=ON`, CTest unit/integration suite, `gbx_sim` host simulator with `--headless` / `--smoke-test` and auto-detected SDL2 320×240 window).
2. `GEARBOX_TARGET=esp32s3` (bare-metal `xtensa-esp32s3-elf-gcc` / `xtensa-esp32s3-elf-g++` toolchain file with `-mlongcalls -mtext-section-literals -ffunction-sections -fdata-sections`).

Out of scope: downloading Espressif binary radio blobs or flashing hardware.

## 2. Public Interfaces & Contracts
- CMake option `GEARBOX_TARGET` (`host` | `esp32s3`, default `host`).
- CMake option `GEARBOX_ENABLE_SANITIZERS` (`ON` | `OFF`, default `ON` on `host`).
- CMake option `GEARBOX_ENABLE_SDL2` (`ON` | `OFF`, auto-detected via `PkgConfig`/`find_package(SDL2 QUIET)` on `host`).
- Interface library `gearbox_compile_options` enforcing `-std=c++20 -fno-exceptions -fno-rtti -ffunction-sections -fdata-sections -Wall -Wextra -Werror -Wpedantic -Wshadow` and `-Wl,--gc-sections`, plus `-fsanitize=address,undefined -fno-omit-frame-pointer` on `host` regardless of `CMAKE_BUILD_TYPE`.

## 3. Strict 4-Layer CMake Target DAG
- **Layer 1:** `GbxFoundation` (STATIC), `GbxCoroutines`, `GbxMemoryManagement` (STATIC with O(1) `TlsfAllocator.cpp`), `GbxBootloader`, `GbxHardwareAbstract`, `GbxHardwareControllers`, `GbxHardwareRealizations`, `GbxDevicesInterfaces`, `GbxDeviceHostSimulator`, `GbxDeviceLilygoTDeckPlus`, `GbxDeviceLilygoTDeckStandard`, `GbxKernelAbi`, `GbxKernelArchitecture`, `GbxKernelMemory`, `GbxKernelProcess`, `GbxKernelImageLoader`, `GbxKernelMessaging`, `GbxKernelVfs`, `GbxKernelCore`.
- **Layer 2 (15 `Api/*` kits):** `GbxApiSystem`, `GbxApiIpc`, `GbxApiStorage`, `GbxApiGraphics`, `GbxApiInput`, `GbxApiUserInterface`, `GbxApiApplication`, `GbxApiPower`, `GbxApiMeshRadio`, `GbxApiNavigation`, `GbxApiNetworking`, `GbxApiSecurity`, `GbxApiMedia`, `GbxApiHardwareIo`, `GbxApiCompanion` — linking **only** `GbxFoundation`, `GbxCoroutines`, and lower-level `GbxApi*` (never `GbxKernel*`, `GbxHardware*`, `GbxDevices*`, or `GbxBootloader`).
- **Layer 3 (`Environment/`):** `GbxEnvironment` aggregating all 14 World1 daemons, linking only `GbxApi*` + `GbxFoundation` + `GbxCoroutines`.
- **Layer 4 (`Applications/`):** `GbxApplications` aggregating all 4 `.gbx` applications, linking only `GbxApi*` + `GbxFoundation` + `GbxCoroutines`.
- **Host Simulator & Tests (`GEARBOX_TARGET=host`):** `GbxHostSystemRuntime` (STATIC), `gbx_sim` executable, and CTest executables `TestFoundationCore`, `TestCoroutinesMemory`, `TestKernelInvariants`, `TestApiLayers`, plus `SimulatorHeadlessSmoke`.

## 4. Implementation Files
1. `CMakeLists.txt` — Root project, options, `gearbox_compile_options`, 4-layer DAG targets, host simulator, and CTest suite.
2. `cmake/esp32s3-toolchain.cmake` — Bare-metal `xtensa-esp32s3-elf` cross-compilation toolchain definition.
3. `CMakePresets.json` — Presets `host-debug`, `host-release`, and `esp32s3-relwithdebinfo`.
4. `scripts/verify.sh` — 4-step verification gate (`check_invariants.py` + `verify_headers.sh`, Host Ninja+ASan/UBSan build + CTest + `gbx_sim --headless --smoke-test`, optional ESP32-S3 cross-compile check).

## 5. Verification & Acceptance Criteria (Default-FAIL until Evaluator Sign-Off)
- [x] `cmake -S . -B build-host -G Ninja -DGEARBOX_TARGET=host -DGEARBOX_ENABLE_SANITIZERS=ON -DCMAKE_BUILD_TYPE=Debug` configures cleanly.
- [x] `cmake --build build-host` compiles all modules with `-Werror` and zero warnings.
- [x] `ctest --test-dir build-host --output-on-failure` passes 100% under ASan + UBSan.
- [x] `./build-host/gbx_sim --headless --smoke-test` exits `0`.
- [x] `./scripts/verify.sh --strict` exits `0`.
