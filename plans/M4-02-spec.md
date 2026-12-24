# Spec: `M4-02` — Pocket PC, Maps, Terminal, Security & Games Wave 2 (`.gbx` Suite)

- **Status:** `implemented` (slices `M4-02A`, `M4-02B`, and `M4-02C` implemented; `GameBoyVm`, `NesVm`, and `ZMachineVm` cores queued in Wave D3)
- **Owner Module(s):** `Applications/{OfflineMaps,Terminal,PocketPim,BookReader,SecurityVault,MediaPlayer,NativeGames,Roguelike,Emulators}`
- **Allowed Write Paths:** `plans/M4-02-spec.md`, `Applications/*/manifest.json`, `Applications/{OfflineMaps,Terminal,PocketPim,BookReader,SecurityVault,MediaPlayer,NativeGames,Roguelike,Emulators}/**`, `Tests/TestApps*Wave2*.cpp`
- **Dependencies:** `M4-01`
- **Privilege Domain:** `World1 (App .gbx)`

---

## 1. Objective & Scope

Deliver the Wave 2 standalone `.gbx` application suite for Gearbox6 OS on **LilyGO T-Deck Plus** (`ESP32-S3`, 320×240 IPS, 16 MB Flash, 8 MB PSRAM) split into three disjoint vertical slices:

- **Slice `M4-02A` (implemented):**
  - `OfflineMaps` (`gbx.offline_maps`): integer fixed-point slippy-tile Mercator projection, GPS fix tracking, stale-expiring LoRa mesh node pin overlay, waypoint CRUD, viewport pan/zoom clamping, checkpoint suspend/resume.
  - `Terminal` (`gbx.terminal`): zero-heap 46×32 VT100/ANSI cell ring buffer (4-byte packed cells), CSI SGR/erase/home parser, UTF-8 handling, scrollback clamping, SSH target parser `[ssh://][user@]host[:port]`, Local/SSH/UART tab switch state, checkpoint suspend/resume.
  - `PocketPim` (`gbx.pocket_pim`): contacts, Markdown notes, priority-sorted tasks, calendar day queries, case-insensitive `AsciiText` search, checkpoint suspend/resume.
  - `BookReader` (`gbx.book_reader`): UTF-8 aware word-wrapping paginator for 320×240, Markdown heading chapter index, reading progress percentage, bookmarks, CRC-checked checkpoint suspend/resume.
- **Slice `M4-02B` (implemented):** `SecurityVault` (`TotpVaultModel`: TOTP + KeePass KDBX4 metadata via `KeyStoreClient`), `MediaPlayer` (`MediaDeckModel`: MP3/OGG playback deck + voice recorder state).
- **Slice `M4-02C` (implemented; expanded VM cores queued in Wave D3):** `NativeGames` (`ArcadeGameEngine`), `Roguelike` (`DungeonEngine`), `Emulators` (`Chip8Vm` implemented; `GameBoyVm`, `NesVm`, and `ZMachineVm` cores queued in Wave D3).

---

## 2. Capability Isolation & Manifest Matrix

All Wave 2 apps compile strictly against Layer 1 freestanding helpers (`Libraries/Foundation`, `Libraries/Coroutines`) and Layer 2 public `Api/` kits. Zero `Kernel/`, `Hardware/`, `Devices/`, `Environment/`, or `soc/` includes are permitted.

| Slice | App ID | PSRAM Quota | Stack | Capabilities (`ServiceCapability.hpp` slugs) | Directory Scopes | Checkpoint Magic |
|---|---|---:|---:|---|---|---|
| M4-02A | `gbx.offline_maps` | 768 KB (`786432`) | 16 KB | `display.access`, `input.consume`, `gnss.location`, `mesh.messaging` | `/sd/maps` (RO), `/sd/waypoints` (RW) | `0x4D415053` (`MAPS`) |
| M4-02A | `gbx.terminal` | 512 KB (`524288`) | 16 KB | `display.access`, `input.consume`, `clipboard.access`, `net.client`, `serial.hardware`, `security.ssh_sign` | none (`[]`) | `0x5445524D` (`TERM`) |
| M4-02A | `gbx.pocket_pim` | 512 KB (`524288`) | 16 KB | `display.access`, `input.consume`, `clipboard.access` | `/sd/pim` (RW) | `0x50494D31` (`PIM1`) |
| M4-02A | `gbx.book_reader` | 512 KB (`524288`) | 16 KB | `display.access`, `input.consume` | `/sd/books` (RO), `/sd/reader_state` (RW) | `0x424F4F4B` (`BOOK`) |
| M4-02B | `gbx.security_vault` | 512 KB (`524288`) | 16 KB | `display.access`, `input.consume`, `clipboard.access`, `security.vault_access`, `security.totp_generate` | `/sd/vault` (RW) | `0x564C5436` (`VLT6`) |
| M4-02B | `gbx.media_player` | 512 KB (`524288`) | 16 KB | `display.access`, `input.consume`, `audio.playback`, `audio.capture` | `/sd/music` (RO), `/sd/recordings` (RW) | `0x4D444B36` (`MDK6`) |
| M4-02C | `gbx.native_games` | 256 KB (`262144`) | 16 KB | `display.access`, `input.consume`, `audio.playback` | `/sd/saves/games` (RW) | `0x47414D45` (`GAME`) |
| M4-02C | `gbx.roguelike` | 256 KB (`262144`) | 16 KB | `display.access`, `input.consume` | `/sd/saves/roguelike` (RW) | `0x524F4755` (`ROGU`) |
| M4-02C | `gbx.emulators` | 2048 KB (`2097152`) | 16 KB | `display.access`, `input.consume`, `audio.playback` | `/sd/roms` (RO), `/sd/saves/emu` (RW) | `0x43485038` (`CHP8`) |

---

## 3. Resource & Safety Budgets (ESP32-S3)

- **Internal SRAM budget:** `0 B` app state in World0 SRAM; all instances execute inside isolated World1 TLSF arenas in PSRAM.
- **Heap discipline:** zero implicit heap allocation (`std::vector`, `std::string`, `std::map`, `std::function`), zero exceptions, zero RTTI, zero `<cmath>` in `OfflineMaps`.
- **OOM suspend/resume guarantee:**
  - Every `M4-02A` app serializes its full active state into a caller-supplied buffer sealed by `gbx::foundation::CheckpointEnvelope` (`magic`, `schemaVersion`, `payloadBytes`, IEEE `CRC-32`).
  - Short buffers return `StatusCode::BufferTooSmall` without partial mutation of live state.
  - Corrupt headers, bad magic, schema mismatch, trailing bytes, or flipped CRC bits fail cleanly and leave the target instance untouched (atomic decode-then-commit).
  - `BookReaderEngine::RestoreCheckpoint` additionally checks the CRC-32 of the currently loaded document so bookmarks cannot be restored onto mismatched content.

---

## 4. Verification Matrix (Default-FAIL)

- [x] `OfflineMaps`: Mercator tile monotonicity/bounds, GPS fix tracking, mesh pin upsert/expiry, waypoint CRUD, pan/zoom clamping, checkpoint round-trip + corruption rejection.
- [x] `Terminal`: 4-byte packed cells, CSI SGR color/bold/`2J`/`K`/`H`, UTF-8 multi-byte Cyrillic round-trip, line wrap + scrollback clamp, SSH target parser (valid + malformed + IPv6), tab switch, checkpoint round-trip + corruption rejection.
- [x] `PocketPim`: contacts/notes/tasks/events CRUD, task priority sorting, calendar day query, case-insensitive `AsciiText` search across tables, checkpoint round-trip + corruption rejection.
- [x] `BookReader`: UTF-8 aware word-wrap without splitting codepoints, Markdown heading chapter extraction, page navigation, reading progress percent, bookmarks CRUD, checkpoint round-trip + wrong-document CRC rejection.
- [x] Canonical `manifest.json` alignment across all 18 apps (exact `kCheckpointMagic` hex constants, `ServiceCapability.hpp` slugs, `/sd` directory scopes, PSRAM quotas) verified by Python audit and `TestAppsCoreWave1A`.
- [x] Wave D3 follow-up: `GameBoyVm` (64 KB/4-bank SM83), `NesVm` (32 KB NROM 6502), and `ZMachineVm` (16 KB v3 IF) under `Applications/Emulators` verified by `TestEmulatorsSuite` (APU/sprites/full commercial ROM expansion tracked in Wave F).
