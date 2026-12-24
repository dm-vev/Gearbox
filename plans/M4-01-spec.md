# Spec: `M4-01` — Core Wave 1 `.gbx` Applications

- **Status:** `implemented` (slices `M4-01A`, `M4-01B`, and `M4-01C` implemented; manifests normalized to canonical `snake_case` schema)
- **Owner Module(s):** `Applications/`, `Tests/`
- **Dependencies:** `M2-02`, `M3-01`, `M3-02`, `M3-03`
- **Privilege Domain:** `World1` (isolated `.gbx` user applications using `Libraries/Foundation`, `Libraries/Coroutines`, and `Api/` only)

---

## 1. Objective & Slice Breakdown

Wave 1 delivers nine core Gearbox6 OS `.gbx` applications split across three disjoint slices:

| Slice | Applications | Primary Responsibility |
|---|---|---|
| **M4-01A** | `Launcher`, `FileManager`, `Shell`, `Profiles` | 4-column home grid & search, virtual SD/flash browser, built-in command shell, Nokia-style communication profiles |
| **M4-01B** | `MeshCommunicator`, `TelegramCommunicator` | Dual-protocol LoRa UI model (`MeshCore`/`Meshtastic`), offline-first Telegram dialog & preview client |
| **M4-01C** | `MailClient`, `RssReader`, `AiAssistant` | Offline IMAP/SMTP client, OPML RSS reader, multi-provider AI chat client |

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

Every `.gbx` application ships a canonical `snake_case` `manifest.json` declaring `app_id`, `display_title_en`, `display_title_ru`, `version`, `kind`, `category`, `psram_quota_bytes`, `main_thread_stack_bytes`, `checkpoint_supported`, `checkpoint_magic` (matching `kCheckpointMagic` hex verbatim), `capabilities` (strictly valid `ServiceCapability.hpp` slugs), and `directory_scopes` (`{"path": "/sd/...", "access": "read_only"|"read_write"}`):

| Slice | App ID | Directory | PSRAM Quota | Stack | Checkpoint Magic | Directory Scopes | Capabilities (`ServiceCapability.hpp`) |
|---|---|---|---:|---:|---|---|---|
| M4-01A | `gbx.launcher` | `Applications/Launcher` | 256 KB (`262144`) | 16 KB | `0x4C4E4348` (`LNCH`) | `/sd/sys/state` (RW) | `display.access`, `input.consume`, `app.intent_dispatch`, `ui.notification_post` |
| M4-01A | `gbx.files` | `Applications/FileManager` | 384 KB (`393216`) | 16 KB | `0x464D4752` (`FMGR`) | `/sd` (RW) | `display.access`, `input.consume`, `clipboard.access` |
| M4-01A | `gbx.shell` | `Applications/Shell` | 256 KB (`262144`) | 16 KB | `0x53484C4C` (`SHLL`) | `/sd` (RO), `/sd/sys/state` (RW) | `display.access`, `input.consume` |
| M4-01A | `gbx.profiles` | `Applications/Profiles` | 128 KB (`131072`) | 16 KB | `0x50524F46` (`PROF`) | `/sd/sys/state` (RW) | `display.access`, `input.consume`, `power.profile_control` |
| M4-01B | `gbx.mesh` | `Applications/MeshCommunicator` | 512 KB (`524288`) | 16 KB | `0x434D4247` (`CMBG`) | `/sd/mesh` (RW) | `display.access`, `input.consume`, `mesh.messaging`, `mesh.radio_admin`, `gnss.location`, `ui.notification_post` |
| M4-01B | `gbx.telegram` | `Applications/TelegramCommunicator` | 512 KB (`524288`) | 16 KB | `0x47544C47` (`GTLG`) | `/sd/telegram` (RW) | `display.access`, `input.consume`, `net.client`, `ui.notification_post` |
| M4-01C | `gbx.mail` | `Applications/MailClient` | 256 KB (`262144`) | 16 KB | `0x474D4C31` (`GML1`) | `/sd/mail` (RW) | `display.access`, `input.consume`, `net.client`, `ui.notification_post` |
| M4-01C | `gbx.rss` | `Applications/RssReader` | 256 KB (`262144`) | 16 KB | `0x47525331` (`GRS1`) | `/sd/rss` (RW) | `display.access`, `input.consume`, `net.client` |
| M4-01C | `gbx.ai` | `Applications/AiAssistant` | 384 KB (`393216`) | 16 KB | `0x47414931` (`GAI1`) | `/sd/ai` (RW) | `display.access`, `input.consume`, `net.client`, `wifi.control` |

Total Wave 1 worst-case concurrent quota cap is `2944 KB` (~2.88 MB PSRAM, leaving > 5.1 MB PSRAM for display framebuffers, caches, and World1 daemon arenas).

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
  - `M4-01A`: `LauncherModel`, `FileBrowserModel`, `ShellCommandRunner`, `ProfileSwitcherModel`
  - `M4-01B`: `MeshChatController`, `TelegramChatController`
  - `M4-01C`: `MailInboxModel`, `RssFeedStore`, `AiSessionModel`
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
| Manifest JSONs | All 18 `Applications/*/manifest.json` files validated in `TestAppsCoreWave1A` against the canonical `snake_case` schema, exact `kCheckpointMagic` hex constants, and `ServiceCapability.hpp` slugs |
| Style & Invariants | `clang-format --dry-run --Werror`, `check_invariants.py --strict`, `lint_embedded.py --strict`, ASan+UBSan standalone test binary exit 0 |
