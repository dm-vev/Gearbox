# M3-03 — Self-Hosted Companion Bridge (`gearbox-bridge`) & `syncd` Offline Queue

## Scope
Contract-aligned binary wire protocol, bounded offline outbox persistence, burst Wi-Fi sync state machine, and stdlib Python reference bridge:

- **Layer 2 (`Api/Companion/`):**
  - `BridgeFrameCodec.{hpp,cpp}` — 20-byte framed binary protocol (`magic=0x58425247` `"GRBX"` LE, `version=1`, `msgType`, `seqId`, `payloadLen`, `payload`, trailing IEEE CRC-32 over header+payload via `Foundation/Crc32`), strict bounds and corruption rejection (`kMaxPayloadBytes = 4096U`).
  - `BridgeMessageCodec.{hpp,cpp}` — bounds-checked codecs for `TelegramDigest`, `MailDigest`, `RssItem`, `AiChunk`, and `BackupChunk` built on `Foundation/BinaryWriter`, `Foundation/BinaryReader`, and `Foundation/AsciiText`.
- **Layer 3 (`Environment/CompanionSyncService/`):**
  - `OfflineOutboxStore.{hpp,cpp}` — bounded FIFO queue (`kCapacity = 16U`, `kMaxEntryPayloadBytes = 128U`) with exponential retry backoff (`1s..60s`), drop-on-ack, permanent drop after `maxRetries`, and atomic `Foundation/CheckpointEnvelope` save/restore (validating full payload before mutating state).
  - `BurstSyncFsm.{hpp,cpp}` — deterministic clock-injected state machine (`Idle → Connecting → Syncing → Flushing → Cooldown`), offline queueing in any state, network/cooldown guards, and bounded burst lease timeout enforcement.
- **Server (`CompanionBridge/`):**
  - `gearbox_bridge.py` — pure stdlib Python reference bridge matching `BridgeFrameCodec` and `BridgeMessageCodec` byte-for-byte, with `--selftest`, `--emit-golden`, `--encode-frame`, and `--decode-frame` CLI helpers.
  - `Dockerfile` — minimal non-root Python 3.12 container packaging `gearbox_bridge.py`.

## Wire Format (`BridgeFrameCodec`, little-endian)
| Offset | Size | Field |
|---|---|---|
| 0 | 4 | `magic` (`0x58425247` `"GRBX"`) |
| 4 | 2 | `version` (`1`) |
| 6 | 2 | `msgType` (`BridgeMessageType`) |
| 8 | 4 | `seqId` |
| 12 | 4 | `payloadLen` (`<= 4096`) |
| 16 | `payloadLen` | `payload` |
| `16 + payloadLen` | 4 | IEEE CRC-32 of bytes `[0 .. 16 + payloadLen)` |

## Style & Modularity Constraints
- Every `.hpp`/`.cpp` file `<= 320` lines (`Tests/TestCompanionSync.cpp` `<= 420` lines); every function `<= 75` lines.
- Allman 4-space `.clang-format`, `PascalCase` types/methods, `m_camelCase` members, `kPascalCase` constants, `[[nodiscard]]` on all `Status`/`Expected`/query methods.
- Zero `<chrono>`, `<iostream>`, `<sstream>`, `<fstream>`, `<thread>`, `<mutex>`, `<condition_variable>`, exceptions, RTTI, or heap STL in `Api/` and `Environment/`.
- Reuses `gbx/Foundation/{Crc32,BinaryWriter,BinaryReader,AsciiText,CheckpointEnvelope}.hpp`.

## Verification
- Standalone `g++ -std=c++20 -fno-exceptions -fno-rtti -Wall -Wextra -Werror -Wpedantic -Wshadow -fsanitize=address,undefined` compile & run of `Tests/TestCompanionSync.cpp`.
- `python3 CompanionBridge/gearbox_bridge.py --selftest`.
- `python3 scripts/check_invariants.py --strict` and `python3 scripts/lint_embedded.py --strict`.
