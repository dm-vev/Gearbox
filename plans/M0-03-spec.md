# M0-03 — Linux Host Simulator (Modular HAL Implementation)

## Scope
Modular, zero-heap host realizations of the core Layer-1 HAL contracts plus headless CI and optional SDL2 presentation tooling:

- **Display (`VirtualDisplayDevice`):** 320×240 RGB565 framebuffer implementing `IDisplayDevice`, partial dirty-rectangle flush tracking, and deterministic `Crc32` frame hashing.
- **Input (`VirtualKeyboardDevice`, `VirtualTrackballDevice`, `VirtualTouchDevice`):** bounded fixed-capacity queues/accumulators implementing `IKeyboardDevice`, `ITrackballDevice`, and `ITouchPanelDevice`.
- **Storage (`BlockStorageBackend`, `VirtualSdStorageDevice`, `HostDirectoryBlockBackend`):** 512-byte sector virtual SD implementing `IBlockStorageDevice` backed by an injectable host-directory/image-file backend.
- **Frame Export & CLI (`PpmFrameExporter`, `SimulatorMain.cpp`):** binary P6 PPM dump, golden frame hash, `--headless --smoke-test`, `--dump-ppm <path>`, `--sd-dir <path>`, and optional SDL2 window presentation.

## Style & Modularity Constraints
- Every new file `<= 280` lines (`Tests/TestHostSimulator.cpp` `<= 320` lines), every function `<= 65` lines.
- Strict Allman 4-space `.clang-format`, `PascalCase` types/new methods, `m_camelCase` members, `[[nodiscard]]` on all `Status`/`Expected`/query methods.
- Reuses `gbx::foundation::Crc32`; zero host-only std headers (`<chrono>`, `<iostream>`, `<thread>`) inside `Devices/`.
- Must pass `./scripts/lint.sh --strict`, `./scripts/verify.sh --strict`, and Helium `gearbox-code-style-review`.

## Verification
- `TestHostSimulator` under ASan+UBSan verifies partial RGB565 updates, `Crc32` golden hash stability, keyboard/trackball/touch event handling, virtual SD persistence round-trip, and P6 PPM export.
- `gbx_sim --headless --smoke-test` exits `0`.
