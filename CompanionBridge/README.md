# Gearbox6 Companion Bridge (`gearbox-bridge`)

Self-hosted companion server for **Gearbox6 OS** (LilyGO T-Deck Plus / ESP32-S3), designed to run on a personal VPS, Raspberry Pi, or home NAS over Docker.

The wire protocol and client APIs are frozen in [`Api/Companion/`](../Api/Companion/include/gbx/Api/Companion/).

---

## 1. Architecture & Responsibilities

The ESP32-S3 handheld keeps battery consumption minimal by operating primarily offline and performing short, bounded **Wi-Fi 2.4 GHz burst syncs** (`BridgeEndpointConfig::wifi_burst_budget`) managed by `Environment/CompanionSyncService`. The companion bridge offloads heavy protocols, media transcoding, and cloud sessions:

| Stream Domain (`StreamDomain`) | Value | Bridge Responsibility | Client Contract |
|---|---|---|---|
| `Control` | `0` | `ClientHello`/`ServerHello` capability negotiation, `Ping`/`Pong`, `SyncDeltaCursor` acks, `OfflineOutboxQueue` delivery | `BridgeSession.hpp`, `SyncDeltaCursor.hpp`, `OfflineOutboxQueue.hpp` |
| `Telegram` | `1` | Persistent Telegram MTProto session, dialog/folder delta sync, voice/photo downscaling | `TelegramClient.hpp`, `TelegramDialog.hpp`, `TelegramMessage.hpp`, `TelegramMediaPreview.hpp` |
| `Mail` | `2` | IMAP/SMTP relay, HTML-to-plain-text extraction, bounded snippet sync | `MailClient.hpp`, `MailAccount.hpp`, `MailFolder.hpp`, `MailMessage.hpp` |
| `Rss` | `3` | Feed polling, Readability article extraction, OPML import/export | `RssClient.hpp`, `RssFeed.hpp`, `RssArticle.hpp`, `OpmlDocument.hpp` |
| `Pim` | `4` | Notes/tasks/calendar delta sync | `SyncDeltaCursor.hpp` |
| `AiAssistant` | `5` | Multi-provider LLM gateway (streaming token chunks over `BridgeDomainStream`) | `AiClient.hpp`, `AiConversation.hpp`, `AiCompletionStream.hpp`, `AiModelInfo.hpp` |
| `MediaProxy` | `6` | On-the-fly image transcoding to `320x240` RGB565 / indexed bitmaps | `TelegramMediaPreview.hpp` |
| `EncryptedBackup` | `7` | Zero-knowledge content-addressed incremental backup vault (ciphertext only) | `EncryptedBackupClient.hpp` |

---

## 2. Transport & Security Contract (`BridgeEndpointConfig`)

- **Transport:** TLS 1.3 (`MutualTlsWebSocket` at `/gbx/v1/mux` default, or `MutualTlsRawStream`) on TCP port `8443`.
- **Certificate Pinning:** SPKI SHA-256 pinning (`networking::SpkiSha256Pin`) enforced by default.
- **Client Authentication:** Hardware-backed World0 KeyStore mTLS client certificate (`security::KeySlotId`) and/or KeyStore bearer token slot; raw secrets are never written in plaintext to `/sd`.
- **Zero-Knowledge Backups:** `EncryptedBackup` chunks are encrypted client-side before leaving the T-Deck Plus.

---

## 3. Binary Multiplexed Frame Wire Format (`BridgeFrameHeader`)

Every frame uses a 20-byte big-endian header followed by `payload_length` bytes (`<= 262,144` bytes):

```text
Offset  Size  Field
------  ----  -----------------------------------------------------------
0       2     Magic Prefix: 0x4742 ("GB")
2       1     Protocol Version: 1
3       1     StreamDomain (0..7)
4       1     FrameOpcode (ClientHello=1 .. OutboxAck=11)
5       1     CompressionFlags (ZstdCompressed=bit0, PresetDict=bit1, Final=bit2, Urgent=bit3)
6       4     Logical Stream ID (big-endian uint32)
10      4     Payload Length in bytes (big-endian uint32, max 262144)
14      4     Payload IEEE CRC32 (big-endian uint32, 0 if empty)
18      2     Header Checksum: low 16 bits of IEEE CRC32(bytes[0..17])
```

Optional Zstandard payload compression (`zstd_level 0..9`, shared preset dictionaries) minimizes Wi-Fi radio airtime per sync burst.

---

## 4. Production Deployment & Verification

`gearbox-bridge` is a live Python 3.12 asyncio TLS 1.3 server with zero external runtime dependencies beyond Pillow (optional for JPEG/PNG/WebP/GIF transcoding).

### Environment Variables

| Variable | Default | Purpose |
|---|---|---|
| `GBX_HOST` / `GBX_PORT` | `127.0.0.1` / `8443` | TLS 1.3 binary frame listener |
| `GBX_CERT_PATH` / `GBX_KEY_PATH` | (required to serve) | Server PEM certificate & private key |
| `GBX_CA_CERT_PATH` | (optional) | Enable strict mTLS client certificate verification |
| `GBX_AUTH_TOKEN` | (required unless `--allow-unauthenticated`) | Constant-time bearer token for `HELLO` |
| `GBX_BACKUP_KEY` | dev ephemeral fallback | Master key for HMAC-SHA256 CTR backup vault |
| `GBX_DATA_DIR` | `./bridge_data` | Persistent storage for chunks, manifests, Mail/RSS/Telegram state |
| `GBX_HEALTH_HOST` / `GBX_HEALTH_PORT` | `127.0.0.1` / `0` (disabled) | Optional HTTP `/healthz` JSON probe endpoint |
| `GBX_TG_BOT_TOKEN` | (optional, loopback if unset) | Live Telegram Bot API adapter |
| `GBX_MAIL_IMAP_HOST`, `GBX_MAIL_USER`, `GBX_MAIL_PASSWORD` | (optional, loopback if unset) | Live IMAP4_SSL + SMTP (465/587) mail relay |
| `GBX_AI_API_URL`, `GBX_AI_API_KEY`, `GBX_AI_MODEL` | (optional, offline mock if unset) | OpenAI-compatible SSE streaming LLM gateway |

### Local Verification & Live Probe

```bash
python3 CompanionBridge/gearbox_bridge.py --selftest
python3 CompanionBridge/test_bridge_e2e.py
python3 CompanionBridge/gearbox_bridge.py --probe --host 127.0.0.1 --port 8443 --cert /opt/gearbox-bridge/certs/server.crt --token "$GBX_AUTH_TOKEN"
```
