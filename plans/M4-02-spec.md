# Spec: `M4-02` — Pocket PC, Maps, Terminal, Security & Games Wave 2 (`.gbx` Suite)

- **Status:** `in_progress` (slice `M4-02A` implemented)
- **Owner Module(s):** `Applications/OfflineMaps`, `Applications/Terminal`, `Applications/PocketPim`, `Applications/BookReader` (+ planned `M4-02B`/`M4-02C` apps)
- **Allowed Write Paths:** `plans/M4-02-spec.md`, `Applications/{OfflineMaps,Terminal,PocketPim,BookReader}/**`, `Tests/TestAppsPocketWave2A.cpp`
- **Dependencies:** `M4-01`
- **Privilege Domain:** `World1 (App .gbx)`

---

## 1. Objective & Scope

Deliver the Wave 2 standalone `.gbx` application suite for Gearbox6 OS on **LilyGO T-Deck Plus** (`ESP32-S3`, 320×240 IPS, 16 MB Flash, 8 MB PSRAM) split into three disjoint vertical slices:

- **Slice `M4-02A` (this increment):**
  - `OfflineMaps` (`gbx.offline_maps`): integer fixed-point slippy-tile Mercator projection, GPS fix tracking, stale-expiring LoRa mesh node pin overlay, waypoint CRUD, viewport pan/zoom clamping, checkpoint suspend/resume.
  - `Terminal` (`gbx.terminal`): zero-heap 46×32 VT100/ANSI cell ring buffer (4-byte packed cells), CSI SGR/erase/home parser, UTF-8 handling, scrollback clamping, SSH target parser `[ssh://][user@]host[:port]`, Local/SSH/UART tab switch state, checkpoint suspend/resume.
  - `PocketPim` (`gbx.pocket_pim`): contacts, Markdown notes, priority-sorted tasks, calendar day queries, case-insensitive `AsciiText` search, checkpoint suspend/resume.
  - `BookReader` (`gbx.book_reader`): UTF-8 aware word-wrapping paginator for 320×240, Markdown heading chapter index, reading progress percentage, bookmarks, CRC-checked checkpoint suspend/resume.
- **Slice `M4-02B` (planned, out of scope here):** `SecurityVault` (TOTP + KeePass KDBX4 via `KeyStoreClient`), `MediaPlayer` (MP3/OGG playback + voice recorder).
- **Slice `M4-02C` (planned, out of scope here):** `NativeGames`, `Roguelike` (Z-machine / turn-based dungeon), `Emulators` (CHIP-8, Game Boy, NES frame-limited cores).

---

## 2. Capability Isolation & Manifest Matrix

All Wave 2 apps compile strictly against Layer 1 freestanding helpers (`Libraries/Foundation`, `Libraries/Coroutines`) and Layer 2 public `Api/` kits. Zero `Kernel/`, `Hardware/`, `Devices/`, `Environment/`, or `soc/` includes are permitted.

| Slice | App ID | PSRAM Quota | Capabilities (`ServiceCapability` slugs) | VFS Scopes | Checkpoint Magic |
|---|---|---|---|---|---|
| M4-02A | `gbx.offline_maps` | 768 KB | `display.access`, `input.consume`, `gnss.location`, `mesh.messaging` | `/sd/maps` (RO), `/sd/waypoints` (RW) | `0x4D415053` (`MAPS`) |
| M4-02A | `gbx.terminal` | 512 KB | `display.access`, `input.consume`, `clipboard.access`, `net.client`, `serial.hardware`, `security.ssh_sign` | none | `0x5445524D` (`TERM`) |
| M4-02A | `gbx.pocket_pim` | 512 KB | `display.access`, `input.consume`, `clipboard.access` | `/sd/pim` (RW) | `0x50494D31` (`PIM1`) |
| M4-02A | `gbx.book_reader` | 512 KB | `display.access`, `input.consume` | `/sd/books` (RO), `/sd/reader_state` (RW) | `0x424F4F4B` (`BOOK`) |
| M4-02B | `gbx.security_vault` | 512 KB | `display.access`, `input.consume`, `clipboard.access`, `security.vault_access`, `security.totp_generate` | `/sd/vault` (RW) | `0x5641554C` (`VAUL`) |
| M4-02B | `gbx.media_player` | 1024 KB | `display.access`, `input.consume`, `audio.playback`, `audio.capture` | `/sd/media` (RO), `/sd/recordings` (RW) | `0x4D454431` (`MED1`) |
| M4-02C | `gbx.native_games` | 512 KB | `display.access`, `input.consume`, `audio.playback` | `/sd/games` (RW) | `0x47414D45` (`GAME`) |
| M4-02C | `gbx.roguelike` | 512 KB | `display.access`, `input.consume` | `/sd/saves` (RW) | `0x524F4755` (`ROGU`) |
| M4-02C | `gbx.emulators` | 2048 KB | `display.access`, `input.consume`, `audio.playback` | `/sd/roms` (RO), `/sd/saves` (RW) | `0x454D5531` (`EMU1`) |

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

- [ ] `OfflineMaps`: Mercator tile monotonicity/bounds, GPS fix tracking, mesh pin upsert/expiry, waypoint CRUD, pan/zoom clamping, checkpoint round-trip + corruption rejection.
- [ ] `Terminal`: 4-byte packed cells, CSI SGR color/bold/`2J`/`K`/`H`, UTF-8 multi-byte Cyrillic round-trip, line wrap + scrollback clamp, SSH target parser (valid + malformed + IPv6), tab switch, checkpoint round-trip + corruption rejection.
- [ ] `PocketPim`: contacts/notes/tasks/events CRUD, task priority sorting, calendar day query, case-insensitive `AsciiText` search across tables, checkpoint round-trip + corruption rejection.
- [ ] `BookReader`: UTF-8 aware word-wrap without splitting codepoints, Markdown heading chapter extraction, page navigation, reading progress percent, bookmarks CRUD, checkpoint round-trip + wrong-document CRC rejection.
- [ ] Host ASan + UBSan standalone test binary exits `0` with `-std=c++20 -fno-exceptions -fno-rtti -Wall -Wextra -Werror -Wpedantic -Wshadow`.
- [ ] `clang-format --dry-run --Werror`, `python3 scripts/check_invariants.py --strict`, and `python3 scripts/lint_embedded.py --strict` pass on all owned files.
