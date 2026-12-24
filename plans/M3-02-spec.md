# M3-02 — Isolated `meshd` Daemon (MeshCore + Meshtastic `<200 ms` Hot-Switch)

## Scope
Dual-stack LoRa mesh codec layer, deduplication, node directory, ACK tracker, in-memory/UDP virtual RF pipe, checkpointed stack persistence, and isolated `meshd` daemon executing rebootless `<200 ms` hot-switches between **MeshCore** and **Meshtastic**:

- **Layer 2 (`Api/MeshRadio/`):**
  - `MeshCoreCodec.{hpp,cpp}` — MeshCore v1 binary frame codec supporting route types (flood, direct, transport), payload types, up to 64 1-byte repeater path hops, 184-byte application payload cap, direct envelope packing, and trailing IEEE CRC-32 via `Foundation/Crc32`.
  - `MeshtasticCodec.{hpp,cpp}` — compact 16-byte Meshtastic LoRa header bit-packing (`hopLimit`, `wantAck`, `viaMqtt`, `hopStart`), 232-byte payload cap, 255-byte SX1262 FIFO max, and trailing IEEE CRC-32 via `Foundation/Crc32`.
  - `DuplicateFilter.{hpp,cpp}` — fixed 128-slot TTL ring filter preventing flooded packet loops, with atomic `Foundation/CheckpointEnvelope` save/restore.
  - `MeshNodeDirectory.{hpp,cpp}` — fixed 64-slot dual-protocol node table enforcing TOFU public-key conflict alerts without clobbering pinned keys, favorite-preserving stale purge, and `CheckpointEnvelope` save/restore.
  - `AckTracker.{hpp,cpp}` — fixed 32-slot pending ACK tracker measuring RTT, scheduling exponential retry backoff, and emitting `MaxRetransmissionsExceeded` exhaustion receipts.
- **Layer 3 (`Environment/MeshRadioService/`):**
  - `VirtualLoraPipe.{hpp,cpp}` — in-memory RF medium matching frequency, bandwidth, spreading factor, and sync word, with deterministic drop/CRC-error/busy-channel injection and CRC-32 framed UDP datagram serialization (`"GBLP"`).
  - `MeshStackPersister.{hpp,cpp}` — `Foundation/CheckpointEnvelope`-sealed persistence for active stack configuration plus opaque MeshCore and Meshtastic state blobs.
  - `MeshDaemon.{hpp,cpp}` — isolated `meshd` daemon enforcing `cap:mesh.radio_raw`, executing `<200 ms` rebootless `MeshCore <-> Meshtastic` hot-switches (preserving rolling hourly airtime accounting and parking inactive-protocol outbox frames), CAD backoff, and full 2-node RX/TX/ACK pumping.

## Wire Formats (Little-Endian)

### MeshCore v1 Frame (`MeshCoreCodec`)
| Offset | Size | Field |
|---|---|---|
| 0 | 1 | `header` (`[1:0]` routeType, `[5:2]` payloadType, `[7:6]` version=0) |
| 1 | 0 or 4 | `transportCode` (present for transport route types) |
| +0 | 1 | `pathLen` (`0..64`) |
| +1 | `pathLen` | `pathHashes` (1-byte repeater hashes) |
| +`pathLen` | 1 | `payloadLen` (`<= 184`) |
| +1 | `payloadLen` | `payload` |
| end-4 | 4 | IEEE CRC-32 over all preceding bytes |

### Meshtastic Compact LoRa Frame (`MeshtasticCodec`)
| Offset | Size | Field |
|---|---|---|
| 0 | 4 | `toNode` (`0xFFFFFFFF` for broadcast) |
| 4 | 4 | `fromNode` |
| 8 | 4 | `packetId` |
| 12 | 1 | `flags` (`[2:0]` hopLimit, `[3]` wantAck, `[4]` viaMqtt, `[7:5]` hopStart) |
| 13 | 1 | `channelHash` |
| 14 | 1 | `nextHop` |
| 15 | 1 | `relayNode` |
| 16 | `payloadLen` | `payload` (`<= 232`, total `<= 255`) |
| end-4 | 4 | IEEE CRC-32 over header + payload |

## Verification
- Standalone `g++ -std=c++20 -fno-exceptions -fno-rtti -Wall -Wextra -Werror -Wpedantic -Wshadow -fsanitize=address,undefined` compile & run of `Tests/TestMeshDaemon.cpp` covering 2-node UTF-8 Cyrillic direct+ACK exchange on both MeshCore and Meshtastic, `<200 ms` hot-switch, capability denial, duplicate/CRC/drop handling, airtime/CAD backoff, and checkpoint restart round-trip.
- `python3 scripts/check_invariants.py --strict` and `python3 scripts/lint_embedded.py --strict`.
