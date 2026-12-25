# M3-03 — Self-Hosted Companion Bridge (`gearbox-bridge`) & `syncd` Offline Queue

## Scope
Contract-aligned binary wire protocol, bounded offline outbox persistence, burst Wi-Fi sync state machine, and stdlib Python reference bridge:

- **Layer 2 (`Api/Companion/`):**
  - `BridgeFrameCodec.{hpp,cpp}` — 20-byte framed binary protocol (`magic=0x58425247` `"GRBX"` LE, `version=1`, `msgType`, `seqId`, `payloadLen`, `payload`, trailing IEEE CRC-32 over header+payload via `Foundation/Crc32`), strict bounds and corruption rejection (`kMaxPayloadBytes = 4096U`).
  - `BridgeMessageCodec.{hpp,cpp}` — bounds-checked codecs for `TelegramDigest`, `MailDigest`, `RssItem`, `AiChunk`, and `BackupChunk` built on `Foundation/BinaryWriter`, `Foundation/BinaryReader`, and `Foundation/AsciiText`.
  - `CborMiniCodec.{hpp,cpp}` — zero-heap RFC 8949 `CborWriter` & `CborReader` matching `CompanionBridge/cbor_codec.py` byte-for-byte (`uint`, `negint`, `bytes`, `text`, array/map headers, `bool`, `null`, bounded `SkipValue`).
- **Layer 3 (`Environment/CompanionSyncService/`):**
  - `OfflineOutboxStore.{hpp,cpp}` — bounded FIFO queue (`kCapacity = 16U`, `kMaxEntryPayloadBytes = 128U`) with exponential retry backoff (`1s..60s`), drop-on-ack, permanent drop after `maxRetries`, and atomic `Foundation/CheckpointEnvelope` save/restore (validating full payload before mutating state).
  - `BurstSyncFsm.{hpp,cpp}` — deterministic clock-injected state machine (`Idle → Connecting → Syncing → Flushing → Cooldown`), offline queueing in any state, network/cooldown guards, and bounded burst lease timeout enforcement.
  - `SyncSessionClient.{hpp,cpp}` — `ISyncTransport` abstraction and zero-heap session client composing `BurstSyncFsm`, `BridgeFrameCodec`, `BridgeMessageCodec`, and `CborMiniCodec` for CBOR `HELLO` auth, `PING`/`PONG`, outbox flush with retry backoff, and inbound `TELEGRAM_DIGEST` ingestion.
- **Server (`CompanionBridge/`):**
  - `cbor_codec.py` — pure-stdlib deterministic RFC 8949 codec (`dumps`/`loads`, canonical bytewise key order, `max_depth=16`, trailing bytes & indefinite length rejection).
  - `media_transcoder.py` — Pillow (`Image.Resampling.LANCZOS`) decoding for `jpeg`/`png`/`webp`/`gif` with `MAX_INPUT_PIXELS` guard and automatic magic-byte detection, falling back cleanly to stdlib PPM/BMP24/raw RGB888.
  - `gearbox_bridge.py` — asyncio TLS 1.3 bridge accepting both CBOR maps (`0xA0..0xBB`/`0xBF`) and JSON control payloads transparently, with fail-closed `allow_unauthenticated=False`.
  - `Dockerfile` — minimal non-root Python 3.12 container installing `pillow` and packaging `cbor_codec.py` + `gearbox_bridge.py`.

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
