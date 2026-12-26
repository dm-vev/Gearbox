#!/usr/bin/env python3
"""Incremental SHA-256 content-addressed encrypted backup repository.

Uses only Python stdlib: HMAC-SHA256 CTR stream encryption + Encrypt-then-MAC
authentication keyed from GBX_BACKUP_KEY. Envelope overhead is 52 bytes so
chunks up to 1996 bytes fit inside BackupChunk's 2048-byte ciphertext limit.
"""

from __future__ import annotations

from dataclasses import dataclass
import hashlib
import hmac
import json
import os
from pathlib import Path
import secrets
import struct
import time

ENVELOPE_MAGIC = b"GBK1"
NONCE_BYTES = 16
TAG_BYTES = 32
ENVELOPE_OVERHEAD = len(ENVELOPE_MAGIC) + NONCE_BYTES + TAG_BYTES  # 52 bytes
DEFAULT_CHUNK_SIZE = 1024
MAX_PLAINTEXT_CHUNK_SIZE = 2048 - ENVELOPE_OVERHEAD  # 1996 bytes


class BackupStoreError(ValueError):
    """Base error for backup repository operations."""


class BackupIntegrityError(BackupStoreError):
    """Raised when chunk/manifest authentication or SHA-256 verification fails."""


@dataclass(frozen=True)
class UploadResult:
    snapshot_id: int
    total_chunks: int
    uploaded_chunks: int
    reused_chunks: int
    total_bytes: int
    snapshot_sha256: str


@dataclass(frozen=True)
class SnapshotManifest:
    snapshot_id: int
    chunk_size: int
    total_bytes: int
    chunk_hashes: list[str]
    snapshot_sha256: str
    created_utc_sec: int


def _derive_keys(master_key: bytes) -> tuple[bytes, bytes]:
    enc_key = hmac.new(master_key, b"gbx-backup-enc-v1", hashlib.sha256).digest()
    mac_key = hmac.new(master_key, b"gbx-backup-mac-v1", hashlib.sha256).digest()
    return enc_key, mac_key


def _keystream_xor(enc_key: bytes, nonce: bytes, data: bytes) -> bytes:
    out = bytearray(len(data))
    counter = 0
    offset = 0
    total = len(data)
    while offset < total:
        block = hmac.new(enc_key, nonce + struct.pack("<Q", counter), hashlib.sha256).digest()
        span = min(len(block), total - offset)
        for i in range(span):
            out[offset + i] = data[offset + i] ^ block[i]
        offset += span
        counter += 1
    return bytes(out)


def encrypt_envelope(master_key: bytes, plaintext: bytes, nonce: bytes | None = None) -> bytes:
    """Encrypt and HMAC-authenticate plaintext into a self-contained envelope."""
    enc_key, mac_key = _derive_keys(master_key)
    iv = nonce if nonce is not None else secrets.token_bytes(NONCE_BYTES)
    if len(iv) != NONCE_BYTES:
        raise BackupStoreError(f"nonce must be {NONCE_BYTES} bytes")
    ciphertext = _keystream_xor(enc_key, iv, plaintext)
    body = ENVELOPE_MAGIC + iv + ciphertext
    tag = hmac.new(mac_key, body, hashlib.sha256).digest()
    return body + tag


def decrypt_envelope(master_key: bytes, envelope: bytes) -> bytes:
    """Verify HMAC-SHA256 tag (constant-time) and decrypt envelope."""
    if len(envelope) < ENVELOPE_OVERHEAD:
        raise BackupIntegrityError("envelope shorter than header+tag")
    if envelope[: len(ENVELOPE_MAGIC)] != ENVELOPE_MAGIC:
        raise BackupIntegrityError("invalid backup envelope magic")
    _, mac_key = _derive_keys(master_key)
    enc_key, _ = _derive_keys(master_key)
    body = envelope[:-TAG_BYTES]
    wire_tag = envelope[-TAG_BYTES:]
    expected_tag = hmac.new(mac_key, body, hashlib.sha256).digest()
    if not hmac.compare_digest(wire_tag, expected_tag):
        raise BackupIntegrityError("backup envelope HMAC mismatch (tampered data or wrong key)")
    nonce = body[len(ENVELOPE_MAGIC) : len(ENVELOPE_MAGIC) + NONCE_BYTES]
    ciphertext = body[len(ENVELOPE_MAGIC) + NONCE_BYTES :]
    return _keystream_xor(enc_key, nonce, ciphertext)


def _atomic_write_bytes(path: Path, data: bytes) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    tmp = path.with_suffix(path.suffix + f".tmp.{os.getpid()}.{secrets.token_hex(4)}")
    try:
        tmp.write_bytes(data)
        os.replace(tmp, path)
    finally:
        if tmp.exists():
            tmp.unlink(missing_ok=True)


def _validate_hex_sha256(digest: str) -> str:
    if len(digest) != 64:
        raise BackupStoreError(f"invalid SHA-256 hex length: {len(digest)}")
    try:
        bytes.fromhex(digest)
    except ValueError as exc:
        raise BackupStoreError("invalid SHA-256 hex characters") from exc
    return digest.lower()


def load_backup_key_from_env() -> bytes:
    """Load backup master key from GBX_BACKUP_KEY, generating a stable local key if unset."""
    raw = os.environ.get("GBX_BACKUP_KEY", "").strip()
    if raw:
        return hashlib.sha256(raw.encode("utf-8")).digest()
    return hashlib.sha256(b"gbx-dev-ephemeral-backup-key").digest()


class BackupStore:
    """Disk-backed content-addressed incremental backup store."""

    def __init__(
        self,
        data_dir: str | Path,
        master_key: bytes | None = None,
        chunk_size: int = DEFAULT_CHUNK_SIZE,
    ) -> None:
        if chunk_size < 16 or chunk_size > MAX_PLAINTEXT_CHUNK_SIZE:
            raise BackupStoreError(
                f"chunk_size must be in [16, {MAX_PLAINTEXT_CHUNK_SIZE}]"
            )
        self._root = Path(data_dir)
        self._chunks_dir = self._root / "chunks"
        self._manifests_dir = self._root / "manifests"
        self._master_key = master_key if master_key is not None else load_backup_key_from_env()
        self._chunk_size = chunk_size
        self._chunks_dir.mkdir(parents=True, exist_ok=True)
        self._manifests_dir.mkdir(parents=True, exist_ok=True)
        self._pending_wire_chunks: dict[int, dict[int, tuple[int, str]]] = {}

    @property
    def chunk_size(self) -> int:
        return self._chunk_size

    def chunk_path(self, chunk_hash: str) -> Path:
        digest = _validate_hex_sha256(chunk_hash)
        return self._chunks_dir / digest[:2] / f"{digest}.gbk"

    def manifest_path(self, snapshot_id: int) -> Path:
        return self._manifests_dir / f"{int(snapshot_id)}.json"

    def has_chunk(self, chunk_hash: str) -> bool:
        return self.chunk_path(chunk_hash).is_file()

    def diff_missing_chunks(self, chunk_hashes: list[str]) -> list[str]:
        return [h for h in chunk_hashes if not self.has_chunk(h)]

    def put_chunk_plaintext(self, plaintext: bytes) -> tuple[str, bool, bytes]:
        """Store plaintext chunk encrypted on disk if missing; returns (sha256, stored_new, envelope)."""
        digest = hashlib.sha256(plaintext).hexdigest()
        path = self.chunk_path(digest)
        if path.is_file():
            return digest, False, path.read_bytes()
        envelope = encrypt_envelope(self._master_key, plaintext)
        _atomic_write_bytes(path, envelope)
        return digest, True, envelope

    def put_chunk_envelope(self, envelope: bytes, expected_sha256: str | None = None) -> tuple[str, bool]:
        """Authenticate, decrypt, SHA-256 verify, and store an encrypted chunk envelope."""
        plaintext = decrypt_envelope(self._master_key, envelope)
        digest = hashlib.sha256(plaintext).hexdigest()
        if expected_sha256 is not None:
            want = _validate_hex_sha256(expected_sha256)
            if not hmac.compare_digest(digest, want):
                raise BackupIntegrityError("chunk plaintext SHA-256 mismatch")
        path = self.chunk_path(digest)
        if path.is_file():
            return digest, False
        _atomic_write_bytes(path, envelope)
        return digest, True

    def ingest_wire_chunk(
        self, snapshot_id: int, chunk_index: int, total_chunks: int, plaintext_bytes: int, envelope: bytes
    ) -> tuple[str, bool, bool]:
        """Store a wire BackupChunk envelope and finalize manifest once all chunks arrive."""
        if total_chunks < 1 or chunk_index < 0 or chunk_index >= total_chunks:
            raise BackupStoreError(f"invalid chunk index {chunk_index}/{total_chunks}")
        bucket = self._pending_wire_chunks.get(snapshot_id)
        if bucket:
            expected_total = next(iter(bucket.values()))[0]
            if expected_total != total_chunks:
                raise BackupIntegrityError(
                    f"snapshot {snapshot_id} total_chunks mismatch: got {total_chunks}, expected {expected_total}"
                )
        plaintext = decrypt_envelope(self._master_key, envelope)
        if len(plaintext) != plaintext_bytes:
            raise BackupIntegrityError(
                f"plaintext length mismatch: got {len(plaintext)}, expected {plaintext_bytes}"
            )
        digest = hashlib.sha256(plaintext).hexdigest()
        path = self.chunk_path(digest)
        if path.is_file():
            stored_new = False
        else:
            _atomic_write_bytes(path, envelope)
            stored_new = True
        bucket = self._pending_wire_chunks.setdefault(snapshot_id, {})
        bucket[chunk_index] = (total_chunks, digest)
        completed = False
        if len(bucket) == total_chunks and all(i in bucket for i in range(total_chunks)):
            hashes = [bucket[i][1] for i in range(total_chunks)]
            full_data = b"".join(self.get_chunk_plaintext(h) for h in hashes)
            manifest = SnapshotManifest(
                snapshot_id=snapshot_id,
                chunk_size=self._chunk_size,
                total_bytes=len(full_data),
                chunk_hashes=hashes,
                snapshot_sha256=hashlib.sha256(full_data).hexdigest(),
                created_utc_sec=int(time.time()),
            )
            self._write_manifest(manifest)
            del self._pending_wire_chunks[snapshot_id]
            completed = True
        return digest, stored_new, completed

    def get_chunk_plaintext(self, chunk_hash: str) -> bytes:
        digest = _validate_hex_sha256(chunk_hash)
        path = self.chunk_path(digest)
        if not path.is_file():
            raise BackupStoreError(f"missing backup chunk: {digest}")
        plaintext = decrypt_envelope(self._master_key, path.read_bytes())
        actual = hashlib.sha256(plaintext).hexdigest()
        if not hmac.compare_digest(actual, digest):
            raise BackupIntegrityError(f"chunk SHA-256 mismatch for {digest}")
        return plaintext

    def _manifest_mac(self, body: dict[str, object]) -> str:
        _, mac_key = _derive_keys(self._master_key)
        canonical = json.dumps(body, sort_keys=True, separators=(",", ":")).encode("utf-8")
        return hmac.new(mac_key, canonical, hashlib.sha256).hexdigest()

    def _write_manifest(self, manifest: SnapshotManifest) -> None:
        body: dict[str, object] = {
            "snapshot_id": manifest.snapshot_id,
            "chunk_size": manifest.chunk_size,
            "total_bytes": manifest.total_bytes,
            "chunk_hashes": manifest.chunk_hashes,
            "snapshot_sha256": manifest.snapshot_sha256,
            "created_utc_sec": manifest.created_utc_sec,
        }
        record = {"manifest": body, "mac_sha256": self._manifest_mac(body)}
        _atomic_write_bytes(self.manifest_path(manifest.snapshot_id), json.dumps(record, indent=2).encode("utf-8"))

    def read_manifest(self, snapshot_id: int) -> SnapshotManifest:
        path = self.manifest_path(snapshot_id)
        if not path.is_file():
            raise BackupStoreError(f"missing snapshot manifest: {snapshot_id}")
        try:
            record = json.loads(path.read_text(encoding="utf-8"))
            body = record["manifest"]
            wire_mac = str(record["mac_sha256"])
        except (ValueError, KeyError, TypeError) as exc:
            raise BackupIntegrityError(f"malformed manifest {snapshot_id}") from exc
        if not hmac.compare_digest(wire_mac, self._manifest_mac(body)):
            raise BackupIntegrityError(f"manifest HMAC mismatch for snapshot {snapshot_id}")
        return SnapshotManifest(
            snapshot_id=int(body["snapshot_id"]),
            chunk_size=int(body["chunk_size"]),
            total_bytes=int(body["total_bytes"]),
            chunk_hashes=[_validate_hex_sha256(str(h)) for h in body["chunk_hashes"]],
            snapshot_sha256=_validate_hex_sha256(str(body["snapshot_sha256"])),
            created_utc_sec=int(body["created_utc_sec"]),
        )

    def upload_snapshot(self, snapshot_id: int, data: bytes) -> UploadResult:
        """Split data into deduplicated encrypted chunks and commit manifest."""
        chunks = [data[i : i + self._chunk_size] for i in range(0, len(data), self._chunk_size)]
        hashes: list[str] = []
        uploaded = 0
        reused = 0
        for chunk in chunks:
            digest, is_new, _ = self.put_chunk_plaintext(chunk)
            hashes.append(digest)
            if is_new:
                uploaded += 1
            else:
                reused += 1
        snap_hash = hashlib.sha256(data).hexdigest()
        manifest = SnapshotManifest(
            snapshot_id=snapshot_id,
            chunk_size=self._chunk_size,
            total_bytes=len(data),
            chunk_hashes=hashes,
            snapshot_sha256=snap_hash,
            created_utc_sec=int(time.time()),
        )
        self._write_manifest(manifest)
        return UploadResult(snapshot_id, len(chunks), uploaded, reused, len(data), snap_hash)

    def restore_snapshot(self, snapshot_id: int) -> bytes:
        """Restore and verify full plaintext bytes for a snapshot."""
        manifest = self.read_manifest(snapshot_id)
        data = b"".join(self.get_chunk_plaintext(h) for h in manifest.chunk_hashes)
        if len(data) != manifest.total_bytes:
            raise BackupIntegrityError(f"snapshot length mismatch: {len(data)} != {manifest.total_bytes}")
        if not hmac.compare_digest(hashlib.sha256(data).hexdigest(), manifest.snapshot_sha256):
            raise BackupIntegrityError(f"snapshot SHA-256 mismatch for {snapshot_id}")
        return data

    def list_snapshots(self) -> list[int]:
        ids: list[int] = []
        for path in sorted(self._manifests_dir.glob("*.json")):
            try:
                ids.append(int(path.stem))
            except ValueError:
                continue
        return sorted(ids)

    def stats(self) -> dict[str, int]:
        chunk_count = 0
        chunk_bytes = 0
        for path in self._chunks_dir.rglob("*.gbk"):
            try:
                chunk_bytes += path.stat().st_size
                chunk_count += 1
            except OSError:
                continue
        return {
            "snapshots": len(self.list_snapshots()),
            "chunks": chunk_count,
            "stored_bytes": chunk_bytes,
            "pending_uploads": len(self._pending_wire_chunks),
        }
