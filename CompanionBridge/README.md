# Gearbox6 Companion Bridge (`gearbox-bridge`)

Self-hosted companion server for **Gearbox6 OS** (LilyGO T-Deck Plus / ESP32-S3), designed to run on a personal VPS, Raspberry Pi, or home NAS directly with Python 3.12 or via Docker.

The wire protocol and client APIs are defined in [`Api/Companion/`](../Api/Companion/include/gbx/Api/Companion/). Both `CompanionBridge/bridge_framing.py` and `Api/Companion/src/{BridgeFrameCodec,BridgeMessageCodec}.cpp` match byte-for-byte.

---

## 1. Architecture & Responsibilities

The ESP32-S3 handheld keeps battery consumption minimal by operating primarily offline and performing short, bounded **Wi-Fi 2.4 GHz burst syncs** managed by `Environment/CompanionSyncService`. The companion bridge offloads heavy protocols, media transcoding, and cloud sessions:

| Service Module | Wire `MessageType` | Bridge Responsibility | Client Contract |
|---|---|---|---|
| Control & Health (`gearbox_bridge.py`) | `HELLO=1`, `HELLO_ACK=2`, `PING=3`, `PONG=4`, `OUTBOX_PUSH=20`, `OUTBOX_ACK=21` | Bearer token auth, monotonic replay guard, `bridge_health` / `bridge_capabilities`, JSON/CBOR control dispatch | `BridgeFrameCodec.hpp`, `BridgeSession.hpp`, `SyncDeltaCursor.hpp`, `OfflineOutboxQueue.hpp` |
| Telegram (`telegram_gateway.py`) | `TELEGRAM_DIGEST=10`, `OUTBOX_PUSH=20` | Telegram Bot API adapter (or loopback), folders/dialogs/digests delta sync, `tg_send`, `tg_media_preview` | `TelegramClient.hpp`, `TelegramDialog.hpp`, `TelegramMessage.hpp`, `TelegramMediaPreview.hpp` |
| Mail (`mail_relay.py`) | `MAIL_DIGEST=11`, `OUTBOX_PUSH=20` | IMAP4_SSL / SMTP (465/587) relay (or loopback), RFC 822 & HTML-to-plain-text extraction, idempotent `mail_send` | `MailClient.hpp`, `MailAccount.hpp`, `MailFolder.hpp`, `MailMessage.hpp` |
| RSS/Atom (`rss_fetcher.py`) | `RSS_ITEM=12`, `OUTBOX_PUSH=20` | Feed polling with SSRF/redirect guards, RSS/Atom parsing, OPML import/export | `RssClient.hpp`, `RssFeed.hpp`, `RssArticle.hpp`, `OpmlDocument.hpp` |
| AI Proxy (`ai_proxy.py`) | `AI_CHUNK=13`, `OUTBOX_PUSH=20` | OpenAI-compatible SSE streaming LLM gateway (or offline mock) with per-session token budget | `AiClient.hpp`, `AiConversation.hpp`, `AiCompletionStream.hpp`, `AiModelInfo.hpp` |
| Media Proxy (`media_transcoder.py`) | `OUTBOX_PUSH=20` (`tg_media_preview`) | On-the-fly PPM/BMP24 (and JPEG/PNG/WebP/GIF with Pillow) downscaling to `320x240` RGB565 LE | `TelegramMediaPreview.hpp` |
| Encrypted Backup (`backup_store.py`) | `BACKUP_CHUNK=14`, `OUTBOX_PUSH=20` | SHA-256 content-addressed deduplicated vault using `GBK1` HMAC-SHA256 CTR + Encrypt-then-MAC envelopes (52B overhead) | `EncryptedBackupClient.hpp` |

---

## 2. Transport & Security Contract

- **Transport:** Raw binary `"GRBX"` frames directly over **TLS 1.3** (`ssl.PROTOCOL_TLS_SERVER`, `minimum_version = TLSv1.3`) on TCP port `8443` (no WebSocket framing wrapper).
- **TLS 1.3 AEAD Cipher Suites:** OpenSSL 3.x TLS 1.3 defaults matching `Api/Networking/include/gbx/Api/Networking/TlsStream.hpp`:
  - `TLS_AES_128_GCM_SHA256` (`0x1301`) — primary bare-metal C++ TLS 1.3 client interop suite (regression-tested via `openssl s_client -tls1_3 -ciphersuites TLS_AES_128_GCM_SHA256` in `test_bridge_e2e.py`)
  - `TLS_AES_256_GCM_SHA384` (`0x1302`) — server/desktop TLS 1.3 suite
  - `TLS_CHACHA20_POLY1305_SHA256` (`0x1303`) — supported by OpenSSL server defaults when negotiated by a client
- **Certificate Pinning:** SPKI SHA-256 pinning (`compute_cert_spki_sha256` / `kDefaultBridgeSpkiPin`).
- **Client Authentication:**
  - Constant-time bearer token verification (`hmac.compare_digest`) on `HELLO` (fail-closed unless `--allow-unauthenticated`).
  - Optional strict **mTLS** client certificate verification when `GBX_CA_CERT_PATH` is set (`ssl.CERT_REQUIRED`).
- **Replay Protection:** Strict monotonic sliding-window guard (`ReplayWindowGuard`, `window_size=64`) over `uint32` `seq_id`; duplicate or stale sequence IDs receive `{"ok":false,"error":"replay_rejected"}`.
- **Encrypted Backup Envelopes:** `BackupChunk` enforces a 2048-byte ciphertext cap. Each `GBK1` envelope carries `magic (4B) + nonce (16B) + HMAC-SHA256 tag (32B) = 52B` overhead, leaving up to `1996B` of plaintext per chunk.

---

## 3. Binary Frame Wire Format (`"GRBX"` Little-Endian + IEEE CRC-32)

Every frame is **little-endian** with a **16-byte header**, variable **payload (`0..4096` bytes)**, and **4-byte trailing IEEE CRC-32** (`MIN_FRAME_BYTES = 20`, `MAX_FRAME_BYTES = 4116`). Matches `BridgeFrameCodec.hpp` and `bridge_framing.py` byte-for-byte:

```text
Offset      Size       Field
----------  ---------  ----------------------------------------------------------------
0           4          uint32  Magic: 0x58425247 ("GRBX" in little-endian: 47 52 42 58)
4           2          uint16  Protocol Version: 1
6           2          uint16  MessageType (see table below)
8           4          uint32  Sequence ID (seq_id, strict monotonic replay guard)
12          4          uint32  Payload Length (payload_len, 0..4096)
16          N          uint8[] Payload bytes (N = payload_len)
16 + N      4          uint32  IEEE CRC-32 (zlib.crc32) over bytes[0 .. 16+N-1] (LE)
```

Python `struct` layouts: header `<IHHII` (16 bytes), trailer `<I` (4 bytes).

### `MessageType` Values

| Name | Value | Payload Format |
|---|---|---|
| `HELLO` | `1` | Raw UTF-8 bearer token, or JSON/CBOR map `{"token": "..."}` |
| `HELLO_ACK` | `2` | ASCII banner `GBX-BRIDGE-V1` |
| `PING` | `3` | Opaque probe bytes |
| `PONG` | `4` | Echoed probe bytes |
| `TELEGRAM_DIGEST` | `10` | Request: JSON/CBOR params (`since_message_id`, `limit`); response: LE `TelegramDigest` structs (`<QQQB` + u16-prefixed UTF-8 `sender`, `preview`) + trailing `OUTBOX_ACK` |
| `MAIL_DIGEST` | `11` | Request: JSON/CBOR params (`account_id`, `since_uid`, `limit`, `folder`); response: LE `MailDigest` structs (`<QQQB` + `sender`, `subject`, `snippet`) + trailing `OUTBOX_ACK` |
| `RSS_ITEM` | `12` | Request: JSON/CBOR params (`feed_id`, `since_article_id`, `limit`, `refresh`); response: LE `RssItem` structs (`<QQQH` + `title`, `url`, `summary`) + trailing `OUTBOX_ACK` |
| `AI_CHUNK` | `13` | LE `AiChunk` struct (`<QIB` + u16-prefixed UTF-8 `token_text`) |
| `BACKUP_CHUNK` | `14` | LE `BackupChunk` struct (`<QIIIH` + ciphertext bytes, max `2048B`) |
| `OUTBOX_PUSH` | `20` | Deterministic RFC 8949 **CBOR** map (first byte `0xA0..0xBB` or `0xBF`) or JSON object (`{...}`) containing `"op"` |
| `OUTBOX_ACK` | `21` | Matching CBOR map or JSON object response (mirrors request encoding) |

All string fields in binary structs use a **2-byte little-endian unsigned length prefix** (`<H`) followed by UTF-8 bytes. Control payloads support both deterministic **RFC 8949 CBOR** (`cbor_codec.py`, canonical bytewise map key order, max nesting depth 16, indefinite lengths rejected) and compact UTF-8 JSON.

---

## 4. Production Deployment & Live Server (`198.244.165.114:8443`)

The default public Gearbox6 CompanionBridge endpoint configured in firmware (`Applications/DesktopShell/include/gbx/Applications/DesktopShell/DesktopShellLiveContext.hpp`) is:

- **Endpoint:** `198.244.165.114:8443` (TLS 1.3 raw `"GRBX"` stream)
- **Public SPKI SHA-256 Pin:** `bumA5xc88ldT1YzRsq77G6ILU42HMmck4cZs6/KBfKo=` (public certificate hash, not a secret)
- **Server Runtime Env File:** `/opt/gearbox-bridge/bridge.env` (managed out-of-band on the server with `chmod 600` — **never** commit tokens, API keys, private keys, or `.env` files to Git)
- **TLS Cert/Key Layout:** `/opt/gearbox-bridge/certs/server.crt` and server private key referenced via `GBX_CERT_PATH` / `GBX_KEY_PATH`

`gearbox-bridge` is a Python 3.12 asyncio TLS 1.3 server with zero required third-party dependencies (optional `pillow` enables JPEG/PNG/WebP/GIF transcoding and is installed in the `Dockerfile`).

### Environment Variables

| Variable | Default | Purpose |
|---|---|---|
| `GBX_HOST` / `GBX_PORT` | `127.0.0.1` / `8443` | TLS 1.3 binary frame listener (`0.0.0.0` in `Dockerfile`) |
| `GBX_CERT_PATH` / `GBX_KEY_PATH` | (required to serve) | Server PEM certificate & private key paths |
| `GBX_CA_CERT_PATH` | (optional) | Enable strict mTLS client certificate verification |
| `GBX_AUTH_TOKEN` | (required unless `--allow-unauthenticated`) | Constant-time bearer token verified on `HELLO` |
| `GBX_BACKUP_KEY` | ephemeral dev fallback | Master key for `GBK1` HMAC-SHA256 CTR backup vault |
| `GBX_DATA_DIR` | `./bridge_data` | Persistent storage for chunks, manifests, Mail/RSS/Telegram state (`/data` in Docker) |
| `GBX_MAX_AI_TOKENS` | service default | Per-session AI token budget cap |
| `GBX_HEALTH_HOST` / `GBX_HEALTH_PORT` | `127.0.0.1` / `0` (disabled) | Optional HTTP `/healthz` JSON probe endpoint (`0.0.0.0:8444` in `Dockerfile`) |
| `GBX_TG_API_ID`, `GBX_TG_API_HASH` | (optional, enables QR login) | Live Telethon MTProto user-account adapter (`tg_auth_status`, `tg_qr_start`, `tg_qr_poll`, `tg_qr_2fa`, `tg_logout`) |
| `GBX_TG_BOT_TOKEN`, `GBX_TG_API_BASE` | (optional, loopback if unset) | Live Telegram Bot API adapter |
| `GBX_MAIL_IMAP_HOST`, `GBX_MAIL_IMAP_PORT`, `GBX_MAIL_SMTP_HOST`, `GBX_MAIL_SMTP_PORT`, `GBX_MAIL_USER`, `GBX_MAIL_PASSWORD`, `GBX_MAIL_FROM` | (optional, loopback if unset) | Live IMAP4_SSL (993) + SMTP (465/587) mail relay |
| `GBX_AI_API_URL`, `GBX_AI_API_KEY`, `GBX_AI_MODEL` | (optional, offline mock if unset) | OpenAI-compatible SSE streaming LLM gateway |

### Docker Build & Run (Example — No Secrets Inline)

```bash
docker build -t gearbox-bridge CompanionBridge/
docker run -d --name gearbox-bridge \
  --env-file /opt/gearbox-bridge/bridge.env \
  -p 8443:8443 -p 127.0.0.1:8444:8444 \
  -v /opt/gearbox-bridge/certs:/certs:ro \
  -v /opt/gearbox-bridge/data:/data \
  gearbox-bridge
```

### Local Verification & Live Probe

```bash
# Golden vector wire-compatibility self-test
python3 CompanionBridge/gearbox_bridge.py --selftest

# Full E2E suite (includes explicit TLS_AES_128_GCM_SHA256 0x1301 OpenSSL interop test)
python3 CompanionBridge/test_bridge_e2e.py -v

# Probe the live TLS 1.3 bridge (token supplied via environment, never hardcoded)
GBX_AUTH_TOKEN="<from /opt/gearbox-bridge/bridge.env>" \
  python3 CompanionBridge/gearbox_bridge.py --probe \
  --host 198.244.165.114 --port 8443 \
  --cert /opt/gearbox-bridge/certs/server.crt

# Verify strict TLS 1.3 TLS_AES_128_GCM_SHA256 (0x1301) handshake with OpenSSL
openssl s_client -connect 198.244.165.114:8443 -tls1_3 \
  -ciphersuites TLS_AES_128_GCM_SHA256 \
  -CAfile /opt/gearbox-bridge/certs/server.crt -brief </dev/null
```
