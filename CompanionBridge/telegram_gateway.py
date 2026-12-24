#!/usr/bin/env python3
"""Telegram gateway interface for gearbox-bridge.

Provides a deterministic in-memory loopback backend by default, plus an optional
live Bot API HTTPS adapter activated when GBX_TG_BOT_TOKEN is set.
"""

from __future__ import annotations

from abc import ABC, abstractmethod
from dataclasses import asdict, dataclass
import json
import os
import time
from typing import Any
import urllib.parse
import urllib.request

from bridge_framing import TelegramDigest

FLAG_OUTGOING = 1 << 0
FLAG_EDITED = 1 << 1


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


class TelegramGateway(ABC):
    """Abstract Telegram bridge gateway."""

    @abstractmethod
    def list_folders(self) -> list[TelegramFolderInfo]:
        raise NotImplementedError

    @abstractmethod
    def list_dialogs(self, folder_id: int | None = None) -> list[TelegramDialogInfo]:
        raise NotImplementedError

    @abstractmethod
    def pull_digests(self, since_message_id: int = 0, limit: int = 16) -> list[TelegramDigest]:
        raise NotImplementedError

    @abstractmethod
    def send_message(self, dialog_id: int, text: str, client_msg_id: str = "") -> SendReceipt:
        raise NotImplementedError

    @abstractmethod
    def fetch_media_preview(self, dialog_id: int, message_id: int) -> MediaPreviewBlob:
        raise NotImplementedError


def _make_sample_ppm(width: int = 16, height: int = 12) -> bytes:
    header = f"P6\n{width} {height}\n255\n".encode("ascii")
    pixels = bytearray()
    for y in range(height):
        for x in range(width):
            pixels.extend(((x * 255) // max(1, width - 1), (y * 255) // max(1, height - 1), 160))
    return header + bytes(pixels)


class LoopbackTelegramGateway(TelegramGateway):
    """Deterministic in-memory Telegram backend for tests and offline operation."""

    def __init__(self, seed_default_data: bool = True) -> None:
        self._folders: list[TelegramFolderInfo] = []
        self._dialogs: dict[int, TelegramDialogInfo] = {}
        self._digests: list[TelegramDigest] = []
        self._media: dict[tuple[int, int], MediaPreviewBlob] = {}
        self._next_msg_id = 100
        self._sent_receipts: dict[str, SendReceipt] = {}
        if seed_default_data:
            self._seed_defaults()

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

    def send_message(self, dialog_id: int, text: str, client_msg_id: str = "") -> SendReceipt:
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
        return receipt

    def fetch_media_preview(self, dialog_id: int, message_id: int) -> MediaPreviewBlob:
        blob = self._media.get((dialog_id, message_id))
        if blob is None:
            raise KeyError(f"no media preview for dialog={dialog_id} message={message_id}")
        return blob

    def list_receipts(self) -> list[dict[str, Any]]:
        return [asdict(r) for r in self._sent_receipts.values()]


class BotApiTelegramGateway(TelegramGateway):
    """Live Telegram Bot API HTTPS adapter using stdlib urllib."""

    def __init__(self, bot_token: str, base_url: str = "https://api.telegram.org", timeout_sec: float = 10.0) -> None:
        if not bot_token:
            raise ValueError("GBX_TG_BOT_TOKEN must be non-empty")
        self._bot_token = bot_token
        self._base_url = base_url.rstrip("/")
        self._timeout_sec = timeout_sec
        self._dialogs: dict[int, TelegramDialogInfo] = {}
        self._digests: list[TelegramDigest] = []
        self._media_file_ids: dict[tuple[int, int], str] = {}
        self._last_update_id = 0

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
            sender = str(sender_obj.get("first_name") or sender_obj.get("title") or "telegram")[:63]
            text = str(msg.get("text") or msg.get("caption") or "[media]")[:255]
            self._digests.append(TelegramDigest(dialog_id, msg_id, ts, 0, sender, text))
            title = str(chat.get("title") or sender)
            self._dialogs[dialog_id] = TelegramDialogInfo(dialog_id, title, 0, 1, msg_id)
            photos = msg.get("photo")
            if isinstance(photos, list) and photos:
                self._media_file_ids[(dialog_id, msg_id)] = str(photos[-1].get("file_id", ""))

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

    def send_message(self, dialog_id: int, text: str, client_msg_id: str = "") -> SendReceipt:
        res = self._api_call("sendMessage", {"chat_id": dialog_id, "text": text})
        msg_id = int(res.get("message_id", 0))
        ts = int(res.get("date", int(time.time())))
        return SendReceipt(True, dialog_id, msg_id, client_msg_id or f"tg-{msg_id}", ts)

    def fetch_media_preview(self, dialog_id: int, message_id: int) -> MediaPreviewBlob:
        file_id = self._media_file_ids.get((dialog_id, message_id))
        if not file_id:
            raise KeyError(f"no Telegram media for dialog={dialog_id} message={message_id}")
        info = self._api_call("getFile", {"file_id": file_id})
        file_path = urllib.parse.quote(str(info["file_path"]))
        dl_url = f"{self._base_url}/file/bot{self._bot_token}/{file_path}"
        with urllib.request.urlopen(dl_url, timeout=self._timeout_sec) as resp:
            raw = resp.read()
        return MediaPreviewBlob(dialog_id, message_id, _sniff_media_format(raw), raw)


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


def create_telegram_gateway() -> TelegramGateway:
    """Create live Bot API gateway when GBX_TG_BOT_TOKEN is set, else loopback."""
    token = os.environ.get("GBX_TG_BOT_TOKEN", "").strip()
    if token:
        base_url = os.environ.get("GBX_TG_API_BASE", "https://api.telegram.org").strip()
        return BotApiTelegramGateway(token, base_url=base_url)
    return LoopbackTelegramGateway()
