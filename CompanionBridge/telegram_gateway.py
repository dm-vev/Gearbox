#!/usr/bin/env python3
"""Telegram gateway interface for gearbox-bridge.

Provides an explicit test-only loopback backend and an optional
live Bot API HTTPS adapter activated when GBX_TG_BOT_TOKEN is set.
"""

from __future__ import annotations

from abc import ABC, abstractmethod
from dataclasses import asdict, dataclass
import json
import os
from pathlib import Path
import secrets
import time
from typing import Any
import urllib.parse
import urllib.request

from bridge_framing import TelegramDigest
from mail_relay import truncate_utf8

FLAG_OUTGOING = 1 << 0
FLAG_EDITED = 1 << 1
MAX_MEDIA_BYTES = 8 * 1024 * 1024


def _atomic_write_json(path: Path, data: dict[str, Any]) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    tmp = path.with_suffix(path.suffix + f".tmp.{os.getpid()}.{secrets.token_hex(4)}")
    try:
        tmp.write_text(json.dumps(data, indent=2, ensure_ascii=False), encoding="utf-8")
        os.replace(tmp, path)
    finally:
        if tmp.exists():
            tmp.unlink(missing_ok=True)


@dataclass(frozen=True)
class TelegramFolderInfo:
    folder_id: int
    title: str
    dialog_ids: list[int]


@dataclass(frozen=True)
class TelegramDialogInfo:
    dialog_id: int
    title: str
    folder_id: int
    unread_count: int
    last_message_id: int


@dataclass(frozen=True)
class SendReceipt:
    ok: bool
    dialog_id: int
    message_id: int
    client_msg_id: str
    timestamp_utc_sec: int


@dataclass(frozen=True)
class MediaPreviewBlob:
    dialog_id: int
    message_id: int
    source_format: str
    data: bytes


@dataclass(frozen=True)
class TelegramAuthState:
    state: str
    mode: str
    qr_url: str = ""
    expires_at: int = 0
    account: str = ""
    error: str = ""


class TelegramGateway(ABC):
    """Abstract Telegram bridge gateway."""

    def auth_status(self) -> TelegramAuthState:
        return TelegramAuthState(state="authorized", mode="default")

    def start_qr_login(self) -> TelegramAuthState:
        return self.auth_status()

    def poll_qr_login(self) -> TelegramAuthState:
        return self.auth_status()

    def submit_2fa_password(self, password: str) -> TelegramAuthState:
        return self.auth_status()

    def logout(self) -> TelegramAuthState:
        return TelegramAuthState(state="unauthenticated", mode="default")

    @abstractmethod
    def list_folders(self) -> list[TelegramFolderInfo]:
        raise NotImplementedError

    @abstractmethod
    def list_dialogs(self, folder_id: int | None = None) -> list[TelegramDialogInfo]:
        raise NotImplementedError

    @abstractmethod
    def pull_digests(self, since_message_id: int = 0, limit: int = 16) -> list[TelegramDigest]:
        raise NotImplementedError

    def pull_page(self, after: int, limit: int) -> tuple[list[TelegramDigest], int]:
        # A dialog's message ID is not a cursor across multiple dialogs.
        if not 0 <= after <= len(self._digests):
            raise ValueError("invalid Telegram cursor")
        page = self._digests[after:after + max(0, min(limit, 64))]
        return page, after + len(page)

    @abstractmethod
    def send_message(self, dialog_id: int, text: str, client_msg_id: str = "", reply_to: int = 0) -> SendReceipt:
        raise NotImplementedError

    @abstractmethod
    def fetch_media_preview(self, dialog_id: int, message_id: int) -> MediaPreviewBlob:
        raise NotImplementedError

    @abstractmethod
    def status(self) -> dict[str, Any]:
        raise NotImplementedError


def _make_sample_ppm(width: int = 16, height: int = 12) -> bytes:
    header = f"P6\n{width} {height}\n255\n".encode("ascii")
    pixels = bytearray()
    for y in range(height):
        for x in range(width):
            pixels.extend(((x * 255) // max(1, width - 1), (y * 255) // max(1, height - 1), 160))
    return header + bytes(pixels)


class LoopbackTelegramGateway(TelegramGateway):
    """Deterministic in-memory (optionally disk-backed) Telegram backend."""

    def __init__(self, seed_default_data: bool = True, state_path: str | Path | None = None) -> None:
        self._state_path = Path(state_path) if state_path is not None else None
        self._folders: list[TelegramFolderInfo] = []
        self._dialogs: dict[int, TelegramDialogInfo] = {}
        self._digests: list[TelegramDigest] = []
        self._media: dict[tuple[int, int], MediaPreviewBlob] = {}
        self._next_msg_id = 100
        self._sent_receipts: dict[str, SendReceipt] = {}
        self._auth_state = TelegramAuthState(state="unauthenticated", mode="loopback")
        self._test_2fa_password = ""
        self._test_pending_2fa = False
        if self._state_path is not None and self._state_path.is_file():
            self._load_state()
        elif seed_default_data:
            self._seed_defaults()
            self._save_state()

    def _load_state(self) -> None:
        if self._state_path is None or not self._state_path.is_file():
            return
        try:
            raw = json.loads(self._state_path.read_text(encoding="utf-8"))
            self._folders = [TelegramFolderInfo(**f) for f in raw.get("folders", [])]
            self._dialogs = {int(d["dialog_id"]): TelegramDialogInfo(**d) for d in raw.get("dialogs", [])}
            self._digests = [TelegramDigest(**m) for m in raw.get("digests", [])]
            self._next_msg_id = int(raw.get("next_msg_id", 100))
            self._sent_receipts = {k: SendReceipt(**v) for k, v in raw.get("sent_receipts", {}).items()}
            self._media[(1001, 2)] = MediaPreviewBlob(1001, 2, "ppm", _make_sample_ppm())
        except (OSError, ValueError, TypeError, KeyError):
            self._seed_defaults()

    def _save_state(self) -> None:
        if self._state_path is None:
            return
        payload = {
            "next_msg_id": self._next_msg_id,
            "folders": [asdict(f) for f in self._folders],
            "dialogs": [asdict(d) for d in self._dialogs.values()],
            "digests": [asdict(m) for m in self._digests],
            "sent_receipts": {k: asdict(v) for k, v in self._sent_receipts.items()},
        }
        _atomic_write_json(self._state_path, payload)

    def _seed_defaults(self) -> None:
        self._folders = [
            TelegramFolderInfo(folder_id=0, title="All", dialog_ids=[1001, 1002]),
            TelegramFolderInfo(folder_id=1, title="Field", dialog_ids=[1001]),
        ]
        self._dialogs = {
            1001: TelegramDialogInfo(1001, "Alice", 1, 1, 2),
            1002: TelegramDialogInfo(1002, "Mesh Ops", 0, 1, 3),
        }
        self._digests = [
            TelegramDigest(1001, 1, 1735000000, 0, "Alice", "Radio check on channel 3"),
            TelegramDigest(1001, 2, 1735000060, 0, "Alice", "Привет, Gearbox6!"),
            TelegramDigest(1002, 3, 1735000120, 0, "Mesh Ops", "Battery telemetry nominal"),
        ]
        self._media[(1001, 2)] = MediaPreviewBlob(1001, 2, "ppm", _make_sample_ppm())
        self._next_msg_id = 100

    def push_digest(self, digest: TelegramDigest) -> None:
        self._digests.append(digest)
        existing = self._dialogs.get(digest.dialog_id)
        if existing is not None:
            self._dialogs[digest.dialog_id] = TelegramDialogInfo(
                dialog_id=existing.dialog_id,
                title=existing.title,
                folder_id=existing.folder_id,
                unread_count=existing.unread_count + (0 if digest.flags & FLAG_OUTGOING else 1),
                last_message_id=max(existing.last_message_id, digest.message_id),
            )
        else:
            self._dialogs[digest.dialog_id] = TelegramDialogInfo(
                digest.dialog_id, digest.sender, 0, 1, digest.message_id
            )
        self._next_msg_id = max(self._next_msg_id, digest.message_id + 1)

    def put_media_preview(self, blob: MediaPreviewBlob) -> None:
        self._media[(blob.dialog_id, blob.message_id)] = blob

    def list_folders(self) -> list[TelegramFolderInfo]:
        return list(self._folders)

    def list_dialogs(self, folder_id: int | None = None) -> list[TelegramDialogInfo]:
        if folder_id is None:
            return sorted(self._dialogs.values(), key=lambda d: d.dialog_id)
        allowed: set[int] = set()
        for folder in self._folders:
            if folder.folder_id == folder_id:
                allowed.update(folder.dialog_ids)
        return sorted(
            (d for d in self._dialogs.values() if d.dialog_id in allowed),
            key=lambda d: d.dialog_id,
        )

    def pull_digests(self, since_message_id: int = 0, limit: int = 16) -> list[TelegramDigest]:
        capped = max(0, min(limit, 64))
        items = [d for d in self._digests if d.message_id > since_message_id]
        return items[:capped]

    def send_message(self, dialog_id: int, text: str, client_msg_id: str = "", reply_to: int = 0) -> SendReceipt:
        if client_msg_id and client_msg_id in self._sent_receipts:
            return self._sent_receipts[client_msg_id]
        if not text:
            raise ValueError("message text must not be empty")
        msg_id = self._next_msg_id
        self._next_msg_id += 1
        now_sec = int(time.time())
        self.push_digest(TelegramDigest(dialog_id, msg_id, now_sec, FLAG_OUTGOING, "self", text[:255]))
        receipt = SendReceipt(True, dialog_id, msg_id, client_msg_id or f"local-{msg_id}", now_sec)
        if client_msg_id:
            self._sent_receipts[client_msg_id] = receipt
        self._save_state()
        return receipt

    def fetch_media_preview(self, dialog_id: int, message_id: int) -> MediaPreviewBlob:
        blob = self._media.get((dialog_id, message_id))
        if blob is None:
            raise KeyError(f"no media preview for dialog={dialog_id} message={message_id}")
        return blob

    def list_receipts(self) -> list[dict[str, Any]]:
        return [asdict(r) for r in self._sent_receipts.values()]

    def auth_status(self) -> TelegramAuthState:
        return self._auth_state

    def start_qr_login(self) -> TelegramAuthState:
        token = secrets.token_urlsafe(32)
        exp = int(time.time()) + 30
        self._test_pending_2fa = False
        self._auth_state = TelegramAuthState(
            state="qr_pending",
            mode="loopback",
            qr_url=f"tg://login?token={token}",
            expires_at=exp,
        )
        return self._auth_state

    def poll_qr_login(self) -> TelegramAuthState:
        return self._auth_state

    def approve_qr_login_for_test(self, *, require_2fa: bool = False, password: str = "", account: str = "Gearbox User") -> None:
        if require_2fa:
            self._test_pending_2fa = True
            self._test_2fa_password = password
            self._auth_state = TelegramAuthState(state="2fa_required", mode="loopback")
        else:
            self._test_pending_2fa = False
            self._auth_state = TelegramAuthState(state="authorized", mode="loopback", account=account)

    def submit_2fa_password(self, password: str) -> TelegramAuthState:
        if self._auth_state.state != "2fa_required":
            return self._auth_state
        if self._test_2fa_password and password != self._test_2fa_password:
            self._auth_state = TelegramAuthState(
                state="2fa_required", mode="loopback", error="wrong_password"
            )
        else:
            self._test_pending_2fa = False
            self._auth_state = TelegramAuthState(
                state="authorized", mode="loopback", account="Gearbox User"
            )
        return self._auth_state

    def logout(self) -> TelegramAuthState:
        self._test_pending_2fa = False
        self._auth_state = TelegramAuthState(state="unauthenticated", mode="loopback")
        return self._auth_state

    def status(self) -> dict[str, Any]:
        return {
            "mode": "loopback",
            "auth_state": self._auth_state.state,
            "dialogs": len(self._dialogs),
            "digests": len(self._digests),
            "sent_receipts": len(self._sent_receipts),
        }


class BotApiTelegramGateway(TelegramGateway):
    """Live Telegram Bot API HTTPS adapter using stdlib urllib."""

    def __init__(
        self,
        bot_token: str,
        base_url: str = "https://api.telegram.org",
        timeout_sec: float = 10.0,
        state_path: str | Path | None = None,
    ) -> None:
        if not bot_token:
            raise ValueError("GBX_TG_BOT_TOKEN must be non-empty")
        self._bot_token = bot_token
        self._base_url = base_url.rstrip("/")
        self._timeout_sec = timeout_sec
        self._state_path = Path(state_path) if state_path is not None else None
        self._dialogs: dict[int, TelegramDialogInfo] = {}
        self._digests: list[TelegramDigest] = []
        self._media_file_ids: dict[tuple[int, int], str] = {}
        self._sent_receipts: dict[str, SendReceipt] = {}
        self._updates: list[int] = []
        self._last_update_id = 0
        self._load_receipts()

    def _load_receipts(self) -> None:
        if self._state_path is None or not self._state_path.is_file():
            return
        try:
            raw = json.loads(self._state_path.read_text(encoding="utf-8"))
            self._sent_receipts = {k: SendReceipt(**v) for k, v in raw.get("sent_receipts", {}).items()}
            self._digests = [TelegramDigest(**m) for m in raw.get("digests", [])]
            self._last_update_id = int(raw.get("last_update_id", 0))
            # Older positional snapshots lack per-digest Bot API update IDs.
            self._updates = [int(u) for u in raw.get("updates", [])]
            if len(self._updates) != len(self._digests):
                self._updates = [0] * len(self._digests)
        except (OSError, ValueError, TypeError, KeyError):
            self._sent_receipts = {}

    def _save_receipts(self) -> None:
        if self._state_path is None:
            return
        _atomic_write_json(
            self._state_path,
            {
                "last_update_id": self._last_update_id,
                "updates": self._updates,
                "digests": [asdict(m) for m in self._digests],
                "sent_receipts": {k: asdict(v) for k, v in self._sent_receipts.items()},
            },
        )

    def _api_call(self, method: str, params: dict[str, Any] | None = None) -> Any:
        url = f"{self._base_url}/bot{self._bot_token}/{method}"
        data = None
        headers: dict[str, str] = {}
        if params is not None:
            data = json.dumps(params).encode("utf-8")
            headers["Content-Type"] = "application/json"
        req = urllib.request.Request(url, data=data, headers=headers, method="POST" if data else "GET")
        with urllib.request.urlopen(req, timeout=self._timeout_sec) as resp:
            payload = json.loads(resp.read().decode("utf-8"))
        if not payload.get("ok"):
            raise RuntimeError(f"Telegram Bot API error: {payload.get('description', 'unknown')}")
        return payload.get("result")

    def pull_updates(self, cursor: int, limit: int) -> tuple[list[TelegramDigest], int]:
        self._poll_updates()
        # Bot message IDs are scoped to a chat. Only update IDs order the combined stream.
        indices = [i for i, update in enumerate(self._updates) if update > cursor][:max(0, min(limit, 64))]
        return [self._digests[i] for i in indices], self._updates[indices[-1]] if indices else cursor

    def _poll_updates(self) -> None:
        updates = self._api_call("getUpdates", {"offset": self._last_update_id + 1, "timeout": 0, "limit": 32})
        for upd in updates or []:
            self._last_update_id = max(self._last_update_id, int(upd.get("update_id", 0)))
            msg = upd.get("message") or upd.get("channel_post")
            if not isinstance(msg, dict):
                continue
            chat = msg.get("chat", {})
            dialog_id = int(chat.get("id", 0))
            msg_id = int(msg.get("message_id", 0))
            ts = int(msg.get("date", int(time.time())))
            sender_obj = msg.get("from") or chat
            sender = sender_obj.get("first_name") or sender_obj.get("title") or "telegram"
            flags = {"channel": 4, "group": 8, "supergroup": 8}.get(chat.get("type"), 0)
            if flags:
                sender = chat.get("title") or sender
            sender = truncate_utf8(str(sender), 63)
            text = truncate_utf8(str(msg.get("text") or msg.get("caption") or "[media]"), 255)
            self._digests.append(TelegramDigest(dialog_id, msg_id, ts, flags, sender, text))
            self._updates.append(self._last_update_id)
            title = str(chat.get("title") or sender)
            self._dialogs[dialog_id] = TelegramDialogInfo(dialog_id, title, 0, 1, msg_id)
            photos = msg.get("photo")
            if isinstance(photos, list) and photos:
                self._media_file_ids[(dialog_id, msg_id)] = str(photos[-1].get("file_id", ""))
        if updates:
            self._save_receipts()

    def list_folders(self) -> list[TelegramFolderInfo]:
        return [TelegramFolderInfo(0, "All", sorted(self._dialogs.keys()))]

    def list_dialogs(self, folder_id: int | None = None) -> list[TelegramDialogInfo]:
        self._poll_updates()
        if folder_id not in (None, 0):
            return []
        return sorted(self._dialogs.values(), key=lambda d: d.dialog_id)

    def pull_digests(self, since_message_id: int = 0, limit: int = 16) -> list[TelegramDigest]:
        self._poll_updates()
        items = [d for d in self._digests if d.message_id > since_message_id]
        return items[: max(0, min(limit, 64))]

    def pull_page(self, after: int, limit: int) -> tuple[list[TelegramDigest], int]:
        self._poll_updates()
        return super().pull_page(after, limit)

    def send_message(self, dialog_id: int, text: str, client_msg_id: str = "", reply_to: int = 0) -> SendReceipt:
        if client_msg_id and client_msg_id in self._sent_receipts:
            return self._sent_receipts[client_msg_id]
        if not text:
            raise ValueError("message text must not be empty")
        params = {"chat_id": dialog_id, "text": text}
        if reply_to:
            params["reply_parameters"] = {"message_id": reply_to}
        res = self._api_call("sendMessage", params)
        msg_id = int(res.get("message_id", 0))
        ts = int(res.get("date", int(time.time())))
        receipt = SendReceipt(True, dialog_id, msg_id, client_msg_id or f"tg-{msg_id}", ts)
        if client_msg_id:
            self._sent_receipts[client_msg_id] = receipt
            self._save_receipts()
        return receipt

    def fetch_media_preview(self, dialog_id: int, message_id: int) -> MediaPreviewBlob:
        file_id = self._media_file_ids.get((dialog_id, message_id))
        if not file_id:
            raise KeyError(f"no Telegram media for dialog={dialog_id} message={message_id}")
        info = self._api_call("getFile", {"file_id": file_id})
        file_path = urllib.parse.quote(str(info["file_path"]))
        dl_url = f"{self._base_url}/file/bot{self._bot_token}/{file_path}"
        with urllib.request.urlopen(dl_url, timeout=self._timeout_sec) as resp:
            raw = resp.read(MAX_MEDIA_BYTES + 1)
        if len(raw) > MAX_MEDIA_BYTES:
            raise RuntimeError(f"Telegram media exceeds {MAX_MEDIA_BYTES} byte limit")
        return MediaPreviewBlob(dialog_id, message_id, _sniff_media_format(raw), raw)

    def status(self) -> dict[str, Any]:
        return {
            "mode": "bot_api",
            "dialogs": len(self._dialogs),
            "digests": len(self._digests),
            "sent_receipts": len(self._sent_receipts),
        }


def _sniff_media_format(data: bytes) -> str:
    if data.startswith(b"P6"):
        return "ppm"
    if data.startswith(b"BM"):
        return "bmp"
    if data.startswith(b"\xff\xd8\xff"):
        return "jpeg"
    if data.startswith(b"\x89PNG"):
        return "png"
    return "unknown"


class UnavailableTelegram(LoopbackTelegramGateway):
    """No bot has been configured. Never acknowledge an undelivered send."""

    def __init__(self) -> None:
        super().__init__(seed_default_data=False)

    def status(self) -> dict[str, Any]:
        return {"mode": "unavailable"}

    def send_message(self, dialog_id: int, text: str, client_msg_id: str = "", reply_to: int = 0) -> SendReceipt:
        raise RuntimeError("Telegram unavailable")


def create_telegram_gateway(data_dir: str | Path | None = None) -> TelegramGateway:
    """Create Telethon QR gateway when API ID/hash are set, else Bot API, else loopback."""
    state_path = (Path(data_dir) / "telegram_state.json") if data_dir is not None else None
    api_id = os.environ.get("GBX_TG_API_ID", "").strip()
    api_hash = os.environ.get("GBX_TG_API_HASH", "").strip()
    if api_id and api_hash and data_dir is not None:
        from telegram_telethon import TelethonTelegramGateway

        return TelethonTelegramGateway(int(api_id), api_hash, Path(data_dir) / "telegram_user")
    token = os.environ.get("GBX_TG_BOT_TOKEN", "").strip()
    if token:
        base_url = os.environ.get("GBX_TG_API_BASE", "https://api.telegram.org").strip()
        return BotApiTelegramGateway(token, base_url=base_url, state_path=state_path)
    return UnavailableTelegram()
