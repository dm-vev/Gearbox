#!/usr/bin/env python3
"""IMAP/SMTP mail relay with HTML-to-plain-text extraction for gearbox-bridge.

Supports live IMAP4_SSL + SMTP (SSL/STARTTLS) when GBX_MAIL_IMAP_HOST and
credentials are configured, plus a persistent deterministic loopback mailbox
for air-gapped operation and end-to-end tests.
"""

from __future__ import annotations

from abc import ABC, abstractmethod
from dataclasses import asdict, dataclass
import email
from email.header import decode_header
from email.message import EmailMessage
from email.utils import parsedate_to_datetime
from html.parser import HTMLParser
import imaplib
import json
import os
from pathlib import Path
import re
import secrets
import smtplib
import ssl
import time
from typing import Any

from bridge_framing import MailDigest

FLAG_SEEN = 1 << 0
FLAG_FLAGGED = 1 << 1
FLAG_HAS_ATTACHMENT = 1 << 2

MAX_SENDER_BYTES = 95
MAX_SUBJECT_BYTES = 127
MAX_SNIPPET_BYTES = 191
MAX_FOLDER_NAME_LEN = 128


def validate_imap_folder(folder: str) -> str:
    """Reject empty, oversized, or control-character-bearing IMAP mailbox names."""
    if not folder or len(folder) > MAX_FOLDER_NAME_LEN:
        raise ValueError(f"invalid IMAP folder length: {len(folder)}")
    if any(ord(ch) < 32 or ord(ch) == 127 for ch in folder):
        raise ValueError("IMAP folder contains illegal control characters")
    if '"' in folder or "\\" in folder:
        raise ValueError("IMAP folder contains illegal quote/escape characters")
    return folder


@dataclass(frozen=True)
class MailAccountInfo:
    account_id: int
    label: str
    email_address: str
    backend: str


@dataclass(frozen=True)
class MailFolderInfo:
    account_id: int
    folder_id: int
    name: str
    unread_count: int
    total_count: int


@dataclass(frozen=True)
class MailSendReceipt:
    ok: bool
    account_id: int
    message_uid: int
    client_msg_id: str
    recipient: str
    subject: str
    timestamp_utc_sec: int


class _HtmlTextExtractor(HTMLParser):
    """Lightweight stdlib HTML-to-plain-text converter ignoring scripts/styles."""

    _SKIP_TAGS = frozenset({"script", "style", "head", "noscript", "svg"})
    _BLOCK_TAGS = frozenset({"p", "div", "br", "li", "tr", "h1", "h2", "h3", "h4", "h5", "h6", "blockquote"})

    def __init__(self) -> None:
        super().__init__(convert_charrefs=True)
        self._skip_depth = 0
        self._parts: list[str] = []

    def handle_starttag(self, tag: str, attrs: list[tuple[str, str | None]]) -> None:
        _ = attrs
        low = tag.lower()
        if low in self._SKIP_TAGS:
            self._skip_depth += 1
        elif self._skip_depth == 0 and low in self._BLOCK_TAGS:
            self._parts.append(" ")

    def handle_endtag(self, tag: str) -> None:
        low = tag.lower()
        if low in self._SKIP_TAGS and self._skip_depth > 0:
            self._skip_depth -= 1
        elif self._skip_depth == 0 and low in self._BLOCK_TAGS:
            self._parts.append(" ")

    def handle_data(self, data: str) -> None:
        if self._skip_depth == 0 and data:
            self._parts.append(data)

    def get_text(self) -> str:
        joined = "".join(self._parts)
        return re.sub(r"\s+", " ", joined).strip()


def html_to_plain_text(html_body: str) -> str:
    """Convert an HTML email body to compact single-spaced plain text."""
    parser = _HtmlTextExtractor()
    parser.feed(html_body)
    parser.close()
    return parser.get_text()


def truncate_utf8(text: str, max_bytes: int) -> str:
    """Truncate text to at most max_bytes UTF-8 bytes without splitting codepoints."""
    raw = text.encode("utf-8", errors="ignore")
    if len(raw) <= max_bytes:
        return text
    return raw[:max_bytes].decode("utf-8", errors="ignore")


def decode_mime_header(value: str | None) -> str:
    """Decode RFC 2047 MIME encoded-word headers into UTF-8 text."""
    if not value:
        return ""
    parts: list[str] = []
    for chunk, charset in decode_header(value):
        if isinstance(chunk, bytes):
            enc = charset or "utf-8"
            try:
                parts.append(chunk.decode(enc, errors="replace"))
            except LookupError:
                parts.append(chunk.decode("utf-8", errors="replace"))
        else:
            parts.append(chunk)
    return re.sub(r"\s+", " ", "".join(parts)).strip()


def parse_rfc822_to_digest(account_id: int, message_uid: int, raw_bytes: bytes, flags: int = 0) -> MailDigest:
    """Parse raw RFC 822 email bytes into a bounded wire MailDigest."""
    msg = email.message_from_bytes(raw_bytes)
    sender = truncate_utf8(decode_mime_header(msg.get("From", "unknown")), MAX_SENDER_BYTES)
    subject = truncate_utf8(decode_mime_header(msg.get("Subject", "(no subject)")), MAX_SUBJECT_BYTES)

    ts = int(time.time())
    date_hdr = msg.get("Date")
    if date_hdr:
        try:
            dt = parsedate_to_datetime(date_hdr)
            if dt is not None:
                ts = max(0, int(dt.timestamp()))
        except (TypeError, ValueError, OverflowError):
            pass

    plain_body = ""
    html_body = ""
    has_attachment = False
    if msg.is_multipart():
        for part in msg.walk():
            disp = str(part.get_content_disposition() or "").lower()
            ctype = part.get_content_type().lower()
            if disp == "attachment":
                has_attachment = True
                continue
            payload = part.get_payload(decode=True)
            if payload is None:
                continue
            charset = part.get_content_charset() or "utf-8"
            try:
                decoded = payload.decode(charset, errors="replace")
            except LookupError:
                decoded = payload.decode("utf-8", errors="replace")
            if ctype == "text/plain" and not plain_body:
                plain_body = decoded
            elif ctype == "text/html" and not html_body:
                html_body = decoded
    else:
        payload = msg.get_payload(decode=True) or b""
        charset = msg.get_content_charset() or "utf-8"
        try:
            decoded = payload.decode(charset, errors="replace")
        except LookupError:
            decoded = payload.decode("utf-8", errors="replace")
        if msg.get_content_type().lower() == "text/html":
            html_body = decoded
        else:
            plain_body = decoded

    body_text = re.sub(r"\s+", " ", plain_body).strip() if plain_body else html_to_plain_text(html_body)
    snippet = truncate_utf8(body_text, MAX_SNIPPET_BYTES)
    final_flags = flags | (FLAG_HAS_ATTACHMENT if has_attachment else 0)
    return MailDigest(account_id, message_uid, ts, final_flags, sender, subject, snippet)


def _atomic_write_json(path: Path, data: dict[str, Any]) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    tmp = path.with_suffix(path.suffix + f".tmp.{os.getpid()}.{secrets.token_hex(4)}")
    try:
        tmp.write_text(json.dumps(data, indent=2, ensure_ascii=False), encoding="utf-8")
        os.replace(tmp, path)
    finally:
        if tmp.exists():
            tmp.unlink(missing_ok=True)


class MailRelay(ABC):
    """Abstract IMAP/SMTP companion mail relay."""

    @abstractmethod
    def list_accounts(self) -> list[MailAccountInfo]:
        raise NotImplementedError

    @abstractmethod
    def list_folders(self, account_id: int = 1) -> list[MailFolderInfo]:
        raise NotImplementedError

    @abstractmethod
    def pull_digests(
        self, account_id: int = 1, since_uid: int = 0, limit: int = 16, folder: str = "INBOX"
    ) -> list[MailDigest]:
        raise NotImplementedError

    @abstractmethod
    def send_mail(
        self, account_id: int, to: str, subject: str, body: str, client_msg_id: str = ""
    ) -> MailSendReceipt:
        raise NotImplementedError

    @abstractmethod
    def status(self) -> dict[str, Any]:
        raise NotImplementedError


class LoopbackMailRelay(MailRelay):
    """Deterministic disk-backed loopback mail relay for offline/test operation."""

    def __init__(self, state_path: str | Path | None = None, seed_default_data: bool = True) -> None:
        self._state_path = Path(state_path) if state_path is not None else None
        self._accounts: list[MailAccountInfo] = [
            MailAccountInfo(1, "Primary", "operator@gearbox6.local", "loopback")
        ]
        self._digests: list[MailDigest] = []
        self._sent_receipts: dict[str, MailSendReceipt] = {}
        self._next_uid = 100
        if self._state_path is not None and self._state_path.is_file():
            self._load_state()
        elif seed_default_data:
            self._seed_defaults()
            self._save_state()

    def _seed_defaults(self) -> None:
        self._digests = [
            MailDigest(
                1,
                1,
                1735000100,
                0,
                "dispatch@gearbox6.local",
                "Field Sync Ready",
                "Companion bridge IMAP/SMTP relay active on TLS 1.3.",
            ),
            MailDigest(
                1,
                2,
                1735000200,
                FLAG_FLAGGED,
                "alerts@gearbox6.local",
                "Battery & Mesh Digest",
                "Проверка кириллицы: T-Deck Plus telemetry nominal.",
            ),
        ]
        self._next_uid = 100

    def _load_state(self) -> None:
        if self._state_path is None or not self._state_path.is_file():
            return
        try:
            raw = json.loads(self._state_path.read_text(encoding="utf-8"))
            self._next_uid = int(raw.get("next_uid", 100))
            self._digests = [MailDigest(**item) for item in raw.get("digests", [])]
            self._sent_receipts = {
                k: MailSendReceipt(**v) for k, v in raw.get("sent_receipts", {}).items()
            }
        except (OSError, ValueError, TypeError, KeyError):
            self._seed_defaults()

    def _save_state(self) -> None:
        if self._state_path is None:
            return
        payload = {
            "next_uid": self._next_uid,
            "digests": [asdict(d) for d in self._digests],
            "sent_receipts": {k: asdict(v) for k, v in self._sent_receipts.items()},
        }
        _atomic_write_json(self._state_path, payload)

    def ingest_raw_rfc822(self, account_id: int, raw_bytes: bytes, flags: int = 0) -> MailDigest:
        uid = self._next_uid
        self._next_uid += 1
        digest = parse_rfc822_to_digest(account_id, uid, raw_bytes, flags=flags)
        self._digests.append(digest)
        self._save_state()
        return digest

    def list_accounts(self) -> list[MailAccountInfo]:
        return list(self._accounts)

    def list_folders(self, account_id: int = 1) -> list[MailFolderInfo]:
        inbox = [d for d in self._digests if d.account_id == account_id]
        unread = sum(1 for d in inbox if not (d.flags & FLAG_SEEN))
        return [
            MailFolderInfo(account_id, 1, "INBOX", unread, len(inbox)),
            MailFolderInfo(account_id, 2, "Sent", 0, len(self._sent_receipts)),
        ]

    def pull_digests(
        self, account_id: int = 1, since_uid: int = 0, limit: int = 16, folder: str = "INBOX"
    ) -> list[MailDigest]:
        _ = folder
        capped = max(0, min(limit, 64))
        items = [d for d in self._digests if d.account_id == account_id and d.message_uid > since_uid]
        return sorted(items, key=lambda d: d.message_uid)[:capped]

    def send_mail(
        self, account_id: int, to: str, subject: str, body: str, client_msg_id: str = ""
    ) -> MailSendReceipt:
        if client_msg_id and client_msg_id in self._sent_receipts:
            return self._sent_receipts[client_msg_id]
        if not to.strip() or "@" not in to:
            raise ValueError("invalid recipient email address")
        if not subject.strip() and not body.strip():
            raise ValueError("subject and body cannot both be empty")
        uid = self._next_uid
        self._next_uid += 1
        now = int(time.time())
        receipt = MailSendReceipt(
            ok=True,
            account_id=account_id,
            message_uid=uid,
            client_msg_id=client_msg_id or f"mail-{uid}",
            recipient=truncate_utf8(to.strip(), MAX_SENDER_BYTES),
            subject=truncate_utf8(subject.strip(), MAX_SUBJECT_BYTES),
            timestamp_utc_sec=now,
        )
        if client_msg_id:
            self._sent_receipts[client_msg_id] = receipt
        self._save_state()
        return receipt

    def status(self) -> dict[str, Any]:
        return {
            "mode": "loopback",
            "accounts": len(self._accounts),
            "digests": len(self._digests),
            "sent_receipts": len(self._sent_receipts),
        }


class ImapSmtpMailRelay(MailRelay):
    """Live IMAP4_SSL + SMTP (SSL or STARTTLS) relay using Python stdlib."""

    def __init__(
        self,
        imap_host: str,
        imap_port: int,
        smtp_host: str,
        smtp_port: int,
        username: str,
        password: str,
        from_address: str = "",
        timeout_sec: float = 15.0,
        state_path: str | Path | None = None,
    ) -> None:
        if not imap_host or not username or not password:
            raise ValueError("IMAP host, username, and password are required")
        self._imap_host = imap_host
        self._imap_port = imap_port
        self._smtp_host = smtp_host or imap_host
        self._smtp_port = smtp_port
        self._username = username
        self._password = password
        self._from_address = from_address or username
        self._timeout_sec = timeout_sec
        self._state_path = Path(state_path) if state_path is not None else None
        self._sent_receipts: dict[str, MailSendReceipt] = {}
        self._load_receipts()

    def _load_receipts(self) -> None:
        if self._state_path is None or not self._state_path.is_file():
            return
        try:
            raw = json.loads(self._state_path.read_text(encoding="utf-8"))
            self._sent_receipts = {
                k: MailSendReceipt(**v) for k, v in raw.get("sent_receipts", {}).items()
            }
        except (OSError, ValueError, TypeError, KeyError):
            self._sent_receipts = {}

    def _save_receipts(self) -> None:
        if self._state_path is None:
            return
        _atomic_write_json(
            self._state_path,
            {"sent_receipts": {k: asdict(v) for k, v in self._sent_receipts.items()}},
        )

    def _open_imap(self) -> imaplib.IMAP4_SSL:
        ctx = ssl.create_default_context()
        conn = imaplib.IMAP4_SSL(self._imap_host, self._imap_port, ssl_context=ctx, timeout=self._timeout_sec)
        conn.login(self._username, self._password)
        return conn

    def list_accounts(self) -> list[MailAccountInfo]:
        return [MailAccountInfo(1, "IMAP", self._from_address, "imap_smtp")]

    def list_folders(self, account_id: int = 1) -> list[MailFolderInfo]:
        with self._open_imap() as conn:
            typ, rows = conn.list()
            if typ != "OK" or not rows:
                return [MailFolderInfo(account_id, 1, "INBOX", 0, 0)]
            folders: list[MailFolderInfo] = []
            for idx, row in enumerate(rows[:32], start=1):
                decoded = row.decode("utf-8", errors="replace") if isinstance(row, bytes) else str(row)
                name = decoded.split('"')[-2] if '"' in decoded else decoded.split()[-1]
                folders.append(MailFolderInfo(account_id, idx, name, 0, 0))
            return folders

    def pull_digests(
        self, account_id: int = 1, since_uid: int = 0, limit: int = 16, folder: str = "INBOX"
    ) -> list[MailDigest]:
        safe_folder = validate_imap_folder(folder)
        capped = max(0, min(limit, 64))
        if capped == 0:
            return []
        with self._open_imap() as conn:
            typ, _ = conn.select(safe_folder, readonly=True)
            if typ != "OK":
                raise RuntimeError(f"IMAP select failed for folder {folder}")
            search_expr = f"UID {since_uid + 1}:*" if since_uid > 0 else "ALL"
            typ, data = conn.uid("search", None, search_expr)
            if typ != "OK":
                raise RuntimeError("IMAP search failed")
            if not data or not data[0]:
                return []
            uids = [int(tok) for tok in data[0].split() if tok.isdigit() and int(tok) > since_uid]
            uids = sorted(uids)[:capped]
            digests: list[MailDigest] = []
            for uid in uids:
                ftyp, msg_data = conn.uid("fetch", str(uid), "(FLAGS BODY.PEEK[])")
                if ftyp != "OK" or not msg_data:
                    raise RuntimeError(f"IMAP fetch failed for UID {uid}")
                raw_bytes = b""
                flags = 0
                for item in msg_data:
                    if isinstance(item, tuple) and len(item) >= 2:
                        meta = item[0].decode("ascii", errors="ignore")
                        if "\\Seen" in meta:
                            flags |= FLAG_SEEN
                        if "\\Flagged" in meta:
                            flags |= FLAG_FLAGGED
                        raw_bytes = item[1]
                        break
                if not raw_bytes:
                    raise RuntimeError(f"Missing IMAP body for UID {uid}")
                digests.append(parse_rfc822_to_digest(account_id, uid, raw_bytes, flags=flags))
            return digests

    def send_mail(
        self, account_id: int, to: str, subject: str, body: str, client_msg_id: str = ""
    ) -> MailSendReceipt:
        if client_msg_id and client_msg_id in self._sent_receipts:
            return self._sent_receipts[client_msg_id]
        if not to.strip() or "@" not in to:
            raise ValueError("invalid recipient email address")
        msg = EmailMessage()
        msg["From"] = self._from_address
        msg["To"] = to.strip()
        msg["Subject"] = subject
        msg.set_content(body)
        ctx = ssl.create_default_context()
        if self._smtp_port == 465:
            with smtplib.SMTP_SSL(self._smtp_host, self._smtp_port, timeout=self._timeout_sec, context=ctx) as smtp:
                smtp.login(self._username, self._password)
                smtp.send_message(msg)
        else:
            with smtplib.SMTP(self._smtp_host, self._smtp_port, timeout=self._timeout_sec) as smtp:
                smtp.starttls(context=ctx)
                smtp.login(self._username, self._password)
                smtp.send_message(msg)
        now = int(time.time())
        receipt = MailSendReceipt(
            ok=True,
            account_id=account_id,
            message_uid=now,
            client_msg_id=client_msg_id or f"smtp-{now}",
            recipient=truncate_utf8(to.strip(), MAX_SENDER_BYTES),
            subject=truncate_utf8(subject.strip(), MAX_SUBJECT_BYTES),
            timestamp_utc_sec=now,
        )
        if client_msg_id:
            self._sent_receipts[client_msg_id] = receipt
            self._save_receipts()
        return receipt

    def status(self) -> dict[str, Any]:
        return {
            "mode": "imap_smtp",
            "imap_host": self._imap_host,
            "smtp_host": self._smtp_host,
            "sent_receipts": len(self._sent_receipts),
        }


class UnavailableMail(LoopbackMailRelay):
    """Explicitly offline when no account is configured."""

    def __init__(self) -> None:
        super().__init__(seed_default_data=False)

    def status(self) -> dict[str, Any]:
        return {"mode": "unavailable"}

    def list_accounts(self) -> list[MailAccountInfo]:
        return []

    def list_folders(self, account_id: int = 1) -> list[MailFolderInfo]:
        return []

    def send_mail(self, account_id: int, to: str, subject: str, body: str, client_msg_id: str = "") -> MailSendReceipt:
        raise RuntimeError("Mail unavailable")


def create_mail_relay(data_dir: str | Path | None = None) -> MailRelay:
    """Create live IMAP/SMTP relay when GBX_MAIL_IMAP_HOST is set, else report unavailable."""
    state_path = (Path(data_dir) / "mail_state.json") if data_dir is not None else None
    imap_host = os.environ.get("GBX_MAIL_IMAP_HOST", "").strip()
    user = os.environ.get("GBX_MAIL_USER", "").strip()
    password = os.environ.get("GBX_MAIL_PASSWORD", "").strip()
    if imap_host and user and password:
        imap_port = int(os.environ.get("GBX_MAIL_IMAP_PORT", "993"))
        smtp_host = os.environ.get("GBX_MAIL_SMTP_HOST", imap_host).strip()
        smtp_port = int(os.environ.get("GBX_MAIL_SMTP_PORT", "465"))
        from_addr = os.environ.get("GBX_MAIL_FROM", user).strip()
        return ImapSmtpMailRelay(
            imap_host, imap_port, smtp_host, smtp_port, user, password, from_address=from_addr, state_path=state_path
        )
    return UnavailableMail()
