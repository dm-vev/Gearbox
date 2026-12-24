# Spec: `M1-04` — T-Deck Plus Hardware HAL

- **Status:** `implemented`
- **Owner Module(s):** `Hardware/Controllers/`, `Devices/LilygoTDeckPlus/`, `Devices/LilygoTDeckStandard/`, `Tests/`
- **Allowed Write Paths:**
  - `plans/M1-04-spec.md`
  - `Hardware/Controllers/include/gbx/Hardware/Controllers/{SpiArbiterQueue,QwertyLayoutMapper,HallTrackballDecoder,TouchPointNormalizer,WakeSourceCoordinator}.hpp`
  - `Hardware/Controllers/src/{SpiArbiterQueue,QwertyLayoutMapper,HallTrackballDecoder,TouchPointNormalizer,WakeSourceCoordinator}.cpp`
  - `Devices/LilygoTDeckPlus/include/gbx/Devices/LilygoTDeckPlus/TDeckPlusBoardProfile.{hpp,cpp}`
  - `Devices/LilygoTDeckStandard/include/gbx/Devices/LilygoTDeckStandard/TDeckStandardBoardProfile.{hpp,cpp}`
  - `Tests/TestHardwareHal.cpp`
- **Dependencies:** `M0-04`, `M1-02`
- **Privilege Domain:** `World0 (Kernel / Hardware HAL)`

---

## 1. Objective & Scope

Implements deterministic, host-testable Layer-1 Hardware HAL building blocks for **LilyGO T-Deck Plus** (and sibling **T-Deck Standard** differentiation):

- Priority-inheriting shared SPI arbiter queue with CS tracking and starvation protection for display (`ST7789`), storage (`microSD`), and radio (`SX1262`) clients.
- 35-key physical QWERTY keyboard layout mapper supporting **EN**, **RU JCUKEN**, and **RU Phonetic** with `Shift`, `Alt`, and `Sym` modifiers and UTF-8 encoding via `gbx::foundation::utf8`.
- Hall-effect edge-triggered (`HIGH <-> LOW`) trackball decoder with per-axis cooldown, cross-axis lockout, synthetic release timeout, and click debounce.
- Capacitive touch point normalizer with axis swap, X/Y flip, optional linear scaling, clamping to `320x240`, and multi-touch contact phase tracking (`Began`/`Moved`/`Stationary`/`Ended`).
- Light-sleep wakeup coordinator assigning `EXT0`/`EXT1` wakeup sources (radio `DIO1`, keyboard IRQ, trackball click, touch IRQ, RTC timer) with low-battery veto and critical-shutdown gating.
- Static board profiles for `LilyGO T-Deck Plus` and `LilyGO T-Deck Standard` with CRC-32 sealed binary identity export reusing `gbx::foundation::BinaryWriter` and `gbx::foundation::Crc32`.

Out of scope: ESP32-S3 SoC register/GDMA drivers, FreeRTOS/ESP-IDF wrappers, VFS mounting, and OS-level input routing.

## 2. Public Interfaces & Contracts

All classes reside strictly inside Layer 1 (`gbx::hardware::controllers`, `gbx::devices::lilygo_tdeck_plus`, `gbx::devices::lilygo_tdeck_standard`), expose zero Layer-2/3/4 dependencies, and keep all `Status`/`Expected`/query methods `[[nodiscard]]`.

1. `SpiArbiterQueue` — `RegisterClient`, `SetStarvationLimit`, `Enqueue`, `GrantNext`, `ReleaseActive`, `CancelTicket`, `ShouldActiveYield`, `ActiveEffectivePriority`, `AssertedChipSelectGpio`, `Snapshot`, `Reset`.
2. `QwertyLayoutMapper` — `SetLayout`, `Layout`, `CycleLayout`, `LayoutName`, `TranslateScanIndex`, `TranslateAscii`, `FindScanIndexForAscii`, `SpecialKeyForScanIndex`, `ToUppercaseCyrillic`.
3. `HallTrackballDecoder` — `Configure`, `Config`, `Reset`, `ProcessSample`, `PollIdleTimeout`, `IsButtonPressed`, `IsMotionActive`, `RejectedCooldownEdges`, `RejectedCrossAxisEdges`.
4. `TouchPointNormalizer` — `Configure`, `Config`, `NormalizePoint`, `ProcessFrame`, `ActiveContactCount`, `Reset`.
5. `WakeSourceCoordinator` — `ConfigurePins`, `ConfigurePolicy`, `Evaluate`, `DecodeWakeCause`, `PinMapping`, `PolicyConfig`.
6. `TDeckPlusBoardProfile` & `TDeckStandardBoardProfile` — static `Pins()`, `Capabilities()`, `BoardName()`, `BoardRevision()`, `BuildWakePinMapping()`, `EncodeSummary()`, `ComputeSummaryCrc32()`.

## 3. Resource & Safety Budgets (ESP32-S3)

- **Internal SRAM budget:** `< 2 KB` total across all five controller instances (100% static fixed-capacity arrays; zero heap allocation).
- **PSRAM budget / quota:** `0 bytes` (World0 resident).
- **Core affinity:** Core 0 (realtime SPI radio IRQ, wake coordination, input decoding).
- **Failure & isolation behavior:** Bounded fixed queues return `QueueFull` / `InvalidArgument` / `InvalidState` / `BufferTooSmall` cleanly. Low-battery readings trigger veto of non-critical wake sources; critical voltage sets `sleepAllowed = false` and `criticalShutdownRequired = true`. Note: on ESP32-S3 hardware, `GPIO 45` (LoRa `DIO1`) is outside the RTC domain (`0..21`) unless routed via an RTC-capable pad or external jumper; `WakeSourceCoordinator` models both the board pin assignment and RTC eligibility cleanly.

## 4. Implementation Plan (File-by-File)

1. `Hardware/Controllers/.../SpiArbiterQueue.{hpp,cpp}` — Priority-inheriting SPI queue, starvation promotion, CS mutual exclusion.
2. `Hardware/Controllers/.../QwertyLayoutMapper.{hpp,cpp}` — 35-key T-Deck matrix tables (EN / RU JCUKEN / RU Phonetic).
3. `Hardware/Controllers/.../HallTrackballDecoder.{hpp,cpp}` — Edge-triggered Hall decoder with cooldown, cross-axis lockout, synthetic release, click debounce.
4. `Hardware/Controllers/.../TouchPointNormalizer.{hpp,cpp}` — `320x240` coordinate transform and 5-point contact phase tracker.
5. `Hardware/Controllers/.../WakeSourceCoordinator.{hpp,cpp}` — `EXT0`/`EXT1` wakeup mask policy and low-battery veto.
6. `Devices/LilygoTDeckPlus/.../TDeckPlusBoardProfile.{hpp,cpp}` — Plus pinout & capabilities (GNSS u-blox, integrated battery ADC, 2000 mAh).
7. `Devices/LilygoTDeckStandard/.../TDeckStandardBoardProfile.{hpp,cpp}` — Standard pinout & capabilities (no GNSS, no integrated battery fuel gauge).
8. `Tests/TestHardwareHal.cpp` — Deterministic host ASan/UBSan test suite covering every controller and board profile.

## 5. Verification & Acceptance Criteria

- [x] Every `.hpp`/`.cpp` file `<= 320` lines (`Tests/TestHardwareHal.cpp` `<= 420` lines), every function `<= 75` lines.
- [x] `clang-format -i -style=file` applied cleanly to all created files.
- [x] Standalone `g++ -std=c++20 -fno-exceptions -fno-rtti -Wall -Wextra -Werror -Wpedantic -Wshadow -fsanitize=address,undefined` compiles and passes `TestHardwareHal`.
- [x] `python3 scripts/check_invariants.py --strict` exits `0`.
- [x] `python3 scripts/lint_embedded.py --strict`: `0` issues across all M1-04 files (note: 1 unrelated `[GOD-FILE]` reported in `Kernel/Messaging/src/PubSubBroker.cpp:421`, outside M1-04 ownership).
