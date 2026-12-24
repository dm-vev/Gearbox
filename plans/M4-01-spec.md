# Spec: `M4-01` — Core Wave 1 `.gbx` Applications

- **Status:** `in_progress` (M4-01A implemented; M4-01B and M4-01C queued)
- **Owner Module(s):** `Applications/`, `Tests/`
- **Dependencies:** `M2-02`, `M3-01`, `M3-02`, `M3-03`
- **Privilege Domain:** `World1` (isolated `.gbx` user applications using `Libraries/Foundation`, `Libraries/Coroutines`, and `Api/` only)

---

## 1. Objective & Slice Breakdown

Wave 1 delivers nine core Gearbox6 OS `.gbx` applications split across three disjoint slices:

| Slice | Applications | Primary Responsibility |
|---|---|---|
| **M4-01A (This Slice)** | `Launcher`, `FileManager`, `Shell`, `Profiles` | 4-column home grid & search, virtual SD/flash browser, built-in command shell, Nokia-style communication profiles |
| **M4-01B (Follow-up)** | `MeshCommunicator`, `TelegramCommunicator` | Dual-protocol LoRa UI model (`MeshCore`/`Meshtastic`), offline-first Telegram dialog & preview client |
| **M4-01C (Follow-up)** | `MailClient`, `RssReader`, `AiAssistant` | Offline IMAP/SMTP client, OPML RSS reader, multi-provider AI chat client |

### Allowed Write Paths (M4-01A)
- `plans/M4-01-spec.md`
- `Applications/Launcher/manifest.json`
- `Applications/Launcher/include/gbx/Applications/Launcher/LauncherModel.hpp`
- `Applications/Launcher/src/LauncherModel.cpp`
- `Applications/FileManager/manifest.json`
- `Applications/FileManager/include/gbx/Applications/FileManager/FileBrowserModel.hpp`
- `Applications/FileManager/src/FileBrowserModel.cpp`
- `Applications/Shell/manifest.json`
- `Applications/Shell/include/gbx/Applications/Shell/ShellCommandRunner.hpp`
- `Applications/Shell/src/ShellCommandRunner.cpp`
- `Applications/Profiles/manifest.json`
- `Applications/Profiles/include/gbx/Applications/Profiles/ProfileSwitcherModel.hpp`
- `Applications/Profiles/src/ProfileSwitcherModel.cpp`
- `Tests/TestAppsCoreWave1A.cpp`

---

## 2. Capability Manifest Schema & PSRAM Quotas

Every `.gbx` application ships a minimal `manifest.json` declaring identity, entry symbol, PSRAM TLSF arena quota, coroutine/task stack budget, suspend state path, and least-privilege capability grants:

| App ID | Directory | Shortcut | PSRAM Quota | Stack | Checkpoint Magic | State Path | Minimal Capabilities |
|---|---|---|---|---|---|---|---|
| `gbx.launcher` | `Applications/Launcher` | `H` | 256 KB | 8 KB | `LNCH` (`0x4C4E4348`) | `/sd/sys/state/gbx.launcher.bin` | `ui.surface`, `ui.input`, `app.launch`, `search.index_read`, `notification.badge_read`, `fs.state_rw` |
| `gbx.files` | `Applications/FileManager` | `F` | 384 KB | 8 KB | `FMGR` (`0x464D4752`) | `/sd/sys/state/gbx.files.bin` | `ui.surface`, `ui.input`, `fs.sd_rw`, `fs.flash_ro`, `fs.state_rw` |
| `gbx.shell` | `Applications/Shell` | `S` | 256 KB | 8 KB | `SHLL` (`0x53484C4C`) | `/sd/sys/state/gbx.shell.bin` | `ui.surface`, `ui.input`, `fs.sd_ro`, `sys.telemetry_read`, `power.profile_read`, `mesh.status_read`, `fs.state_rw` |
| `gbx.profiles` | `Applications/Profiles` | `P` | 128 KB | 4 KB | `PROF` (`0x50524F46`) | `/sd/sys/state/gbx.profiles.bin` | `ui.surface`, `ui.input`, `power.profile_rw`, `notification.policy_write`, `fs.state_rw` |
| `gbx.mesh` | `Applications/MeshCommunicator` | `M` | 512 KB | 8 KB | `MESH` (`0x4D455348`) | `/sd/sys/state/gbx.mesh.bin` | `ui.surface`, `ui.input`, `mesh.client`, `location.read`, `fs.state_rw` |
| `gbx.telegram` | `Applications/TelegramCommunicator` | `T` | 768 KB | 12 KB | `TLGM` (`0x544C474D`) | `/sd/sys/state/gbx.telegram.bin` | `ui.surface`, `ui.input`, `sync.telegram`, `fs.sd_rw`, `fs.state_rw` |
| `gbx.mail` | `Applications/MailClient` | `E` | 640 KB | 10 KB | `MAIL` (`0x4D41494C`) | `/sd/sys/state/gbx.mail.bin` | `ui.surface`, `ui.input`, `sync.mail`, `fs.sd_rw`, `fs.state_rw` |
| `gbx.rss` | `Applications/RssReader` | `R` | 512 KB | 8 KB | `RSSR` (`0x52535352`) | `/sd/sys/state/gbx.rss.bin` | `ui.surface`, `ui.input`, `sync.rss`, `fs.sd_rw`, `fs.state_rw` |
| `gbx.ai` | `Applications/AiAssistant` | `A` | 768 KB | 12 KB | `AICH` (`0x41494348`) | `/sd/sys/state/gbx.ai.bin` | `ui.surface`, `ui.input`, `net.ai_gateway`, `fs.sd_rw`, `fs.state_rw` |

Total Wave 1 worst-case concurrent quota cap is bounded under 4.0 MB PSRAM (leaving > 4.0 MB PSRAM for display framebuffers, caches, and World1 daemon arenas).

---

## 3. Suspend / Resume Checkpoint Contract

All Wave 1 applications serialize non-secret resumable UI state through `gbx::foundation::CheckpointEnvelope` (`16`-byte little-endian header: `magic`, `schemaVersion`, `payloadBytes`, `payloadCrc32` using IEEE 802.3 CRC-32) paired with `gbx::foundation::BinaryWriter` and `gbx::foundation::BinaryReader`.

1. **Schema version:** `1U` across all M4-01A apps.
2. **Atomicity:** Restores deserialize into temporary validated state first; malformed magic, version mismatch, truncated length, trailing garbage, bad CRC-32, or out-of-range field values leave live state untouched and return an error `Status`.
3. **Zero heap:** Payload encoding/decoding operates exclusively over caller-provided `std::span<std::uint8_t>` buffers.
4. **No secret persistence:** State files never contain PINs, keys, vault contents, or credentials.

---

## 4. Layer 4 Isolation & Module Contracts

- Unique namespaces avoid collision with legacy headers:
  - `gbx::apps::launcher::LauncherModel`
  - `gbx::apps::file_manager::FileBrowserModel`
  - `gbx::apps::shell::ShellCommandRunner`
  - `gbx::apps::profiles::ProfileSwitcherModel`
- Strict include boundary: only `gbx/Foundation/*`, `gbx/Coroutines/*`, `gbx/Api/*`, and the app's own headers.
- Freestanding C++20 subset: `-fno-exceptions -fno-rtti`, zero heap STL containers, zero host-only std headers.

---

## 5. Verification Matrix (M4-01A)

| Check | Requirement |
|---|---|
| `LauncherModel` | 18-app catalog, 4-column grid clamping, EN/RU titles, unread badge totals, ranked universal search (exact > shortcut > prefix > substring), checkpoint round-trip & corruption rejection |
| `FileBrowserModel` | Virtual roots (`/sd`, `/flash`, `/dev`, `/sys`, `/srv`), sort modes, breadcrumb formatting, traversal rejection (`..`, `\`, relative), read-only enforcement, select/copy/move/delete/mkdir state machine, checkpoint round-trip & corruption rejection |
| `ShellCommandRunner` | All 12 built-ins (`help`, `ls`, `cd`, `pwd`, `cat`, `ps`, `free`, `uptime`, `profile`, `radio`, `clear`, `echo`), quoted tokenizer & unclosed-quote error, history ring buffer navigation, checkpoint round-trip & corruption rejection |
| `ProfileSwitcherModel` | All 5 Nokia-style profiles (`Normal`, `Silent`, `Outdoor`, `Eco`, `Airplane`), radio/backlight/vibration/Wi-Fi burst policy flags, timed silent override expiration & manual cancel, overflow safety, checkpoint round-trip & corruption rejection |
| Manifest JSONs | All 4 `manifest.json` files exist, valid JSON structure, minimal capability lists, PSRAM quota bounds |
| Style & Invariants | `clang-format --dry-run --Werror`, `check_invariants.py --strict`, `lint_embedded.py --strict`, ASan+UBSan standalone test binary exit 0 |
