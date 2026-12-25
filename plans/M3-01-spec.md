# Spec: `M3-01` — Wi-Fi/BLE OSI Adapter, lwIP + TLS, Crypto Keymaster & Panic Mode

- **Status:** `in_progress` (M3-01A + M3-01B crypto hook / Wi-Fi OSI table / TLS 1.3 record layer implemented; CMake/board wiring pending)
- **Owner Module(s):** `Api/Security/`, `Environment/SecurityVaultService/`, `Tests/`
- **Allowed Write Paths (M3-01A):**
  - `plans/M3-01-spec.md`
  - `Api/Security/include/gbx/Api/Security/{Sha256Engine,HmacEngine,Aes256Cipher,EntropyMonitor}.hpp`
  - `Api/Security/src/{Sha256Engine,HmacEngine,Aes256Cipher,EntropyMonitor}.cpp`
  - `Environment/SecurityVaultService/include/gbx/Environment/SecurityVaultService/KeymasterStore.hpp`
  - `Environment/SecurityVaultService/src/KeymasterStore.cpp`
  - `Tests/TestCryptoKeymaster.cpp`
- **Dependencies:** `M1-04`, `M2-01` (M3-01A primitives are host-standalone and depend only on `Libraries/Foundation` + `Api/Security/SecureBuffer.hpp`)
- **Privilege Domain:** `World0 (ESP32-S3 hardware crypto/TRNG + Wi-Fi OSI)` / `World1 (Api/Security & SecurityVaultService)`

---

## 1. Objective & Scope

Milestone `M3-01` is sliced into two clean deliverables:

- **M3-01A (This Slice — Crypto Primitives & Keymaster/Panic Mode):**
  - Freestanding C++20 software cryptographic primitives under `Api/Security/` verified against FIPS/RFC/NIST test vectors on Linux Host (ASan + UBSan):
    - `Sha256Engine` — FIPS 180-4 SHA-256 streaming & one-shot hash.
    - `HmacEngine` — RFC 2104 HMAC-SHA-256, RFC 5869 HKDF-SHA-256, RFC 8018 PBKDF2-HMAC-SHA-256.
    - `Aes256Cipher` — FIPS 197 AES-256, NIST SP 800-38A AES-256-CTR, NIST SP 800-38D AES-256-GCM with constant-time tag verification and fail-closed plaintext zeroization.
    - `EntropyMonitor` — NIST SP 800-90B startup, Repetition Count Test (RCT), and Adaptive Proportion Test (APT) health checks gating a SHA-256 counter DRBG (fail-closed on fault).
  - `KeymasterStore` under `Environment/SecurityVaultService/`:
    - Domain-isolated key slots (`Vault`, `Ssh`, `Tls`, `Mesh`, `Backup`) with **zero raw key export** (operations execute inside the store via `EncryptWithSlot`, `DecryptWithSlot`, `SignWithSlot`).
    - Constant-time Primary / Decoy / Panic PIN evaluation (no early-exit across slots), PBKDF2-HMAC-SHA-256 salted verifiers, exponential brute-force cooldown.
    - Strict Primary vs Decoy partition isolation (slots created in one mode are inaccessible in the other).
    - Volatile key wipe on `LockSession()` and full verifier + volatile wipe on `EmergencyPanicWipe()`, invoking registered `WipeCallback` hooks.
    - Atomic CRC-32 `CheckpointEnvelope` persistence for non-secret metadata and salted PIN verifiers only (never raw keys).
- **M3-01B (Follow-up Slice):**
  - [x] `Api/Security/CryptoBackendHook.{hpp,cpp}` wired into `Sha256Engine` and `Aes256Cipher` with software fallback.
  - [x] `Hardware/Realizations/Esp32S3WifiOsiTable.{hpp,cpp}` C-compatible `GbxWifiOsiFuncsTable` trampoline layer over `Esp32S3WifiOsiAdapter`.
  - [x] `Api/Networking/TlsRecordSession.{hpp,cpp}` zero-heap RFC 8446 §5.2/§7.3 TLS 1.3 AEAD record layer (`AES-256-GCM`, `HKDF-Expand-Label`, `KeyUpdate()`).
  - [ ] CMake target wiring, `TDeckPlusMain` registration of `Esp32S3CryptoAccel` & `Esp32S3WifiOsiAdapter`, lwIP TCP/IP integration, and TLS 1.3 handshake glue.

---

## 2. Public Interfaces & Contracts

### Layer 2 — `gbx::api::security`
- `Sha256Engine`: `Reset()`, `Update(span)`, `Finalize(outDigest)`, `Finalize()`, `Wipe()`, `Compute(data)`, `ComputeInto(data, outDigest)`.
- `HmacEngine`: `Init(key)`, `Update(data)`, `Finalize(outTag)`, `Wipe()`, `Compute(key, msg)`, `VerifyConstantTime(key, msg, tag)`, `HkdfExtract(...)`, `HkdfExpand(...)`, `HkdfDerive(...)`, `Pbkdf2Derive(...)`.
- `Aes256Cipher`: `SetKey(key)`, `Wipe()`, `IsKeyLoaded()`, `EncryptBlock(in, out)`, `ApplyCtr(iv, in, out)`, `SealGcm(nonce, aad, pt, ct, outTag)`, `OpenGcm(nonce, aad, ct, tag, pt)`.
- `EntropyMonitor`: `FeedSample(u8)`, `FeedEntropy(span)`, `Reseed(span)`, `Generate(out)`, `Reset()`, `Wipe()`, `Status()`, `IsHealthy()`, `RctFailureCount()`, `AptFailureCount()`, `TotalSamplesAccepted()`, `DrbgCounter()`.

### Layer 3 — `gbx::environment::security_vault_service`
- `KeymasterStore`:
  - `ProvisionPins(primaryPin, decoyPin, panicPin, entropy)`
  - `RegisterWipeCallback(callback, userContext)`
  - `SubmitPin(pin, nowMs) -> Expected<PinOutcome>`
  - `LockSession()`, `EmergencyPanicWipe()`
  - `GenerateSlotKey(domain, label, entropy) -> Expected<KeySlotHandle>`
  - `EncryptWithSlot(...)`, `DecryptWithSlot(...)`, `SignWithSlot(...)`, `DestroySlot(...)`
  - `SaveVerifierCheckpoint(dst, scratch)`, `LoadVerifierCheckpoint(envelope)`
  - `Mode()`, `FailedAttempts()`, `CooldownUntilMs()`, `ActiveSlotCount()`, `GetSlotMetadata(handle)`

---

## 3. Resource & Safety Budgets (ESP32-S3)

- **Static / Stack footprint (M3-01A):**
  - `Sha256Engine`: ~112 bytes (state + 64-byte block + counter).
  - `HmacEngine`: ~240 bytes (inner/outer SHA-256 contexts + pad block).
  - `Aes256Cipher`: ~256 bytes (60 × `u32` expanded round keys + loaded flag).
  - `EntropyMonitor`: ~128 bytes (DRBG key/counter + RCT/APT counters).
  - `KeymasterStore`: ~1.1 KB (3 salted verifiers + 8 × 32-byte slots + metadata + 8 callback entries). Zero dynamic heap allocation.
- **Core affinity:** Pure re-entrant/instance-scoped objects; usable on Core 0 (crypto/radio) or Core 1 (`SecurityVaultService` daemon).
- **Failure & isolation behavior:**
  - Software AES-256 uses a compact S-box fallback on Host; production ESP32-S3 offloads to the hardware AES peripheral in World0.
  - GCM decryption verifies the tag in constant time before decrypting and zeroes the output buffer on failure.
  - `EntropyMonitor` fails closed on RCT/APT fault: zeroes DRBG key and rejects further `Generate()` calls until `Reset()` + fresh startup entropy.
  - `KeymasterStore` never returns raw key bytes to callers and zeroes all sensitive state on lock, panic, or destruction.

---

## 4. Implementation Plan (File-by-File)

1. `Api/Security/include/gbx/Api/Security/Sha256Engine.hpp` + `Api/Security/src/Sha256Engine.cpp`
2. `Api/Security/include/gbx/Api/Security/HmacEngine.hpp` + `Api/Security/src/HmacEngine.cpp`
3. `Api/Security/include/gbx/Api/Security/Aes256Cipher.hpp` + `Api/Security/src/Aes256Cipher.cpp`
4. `Api/Security/include/gbx/Api/Security/EntropyMonitor.hpp` + `Api/Security/src/EntropyMonitor.cpp`
5. `Environment/SecurityVaultService/include/gbx/Environment/SecurityVaultService/KeymasterStore.hpp` + `Environment/SecurityVaultService/src/KeymasterStore.cpp`
6. `Tests/TestCryptoKeymaster.cpp`

---

## 5. Verification & Acceptance Criteria (Default-FAIL)

- [x] Every new `.hpp`/`.cpp` file `<= 350` lines (`Tests/*.cpp` `<= 440` lines), every function `<= 80` lines.
- [x] `clang-format -i -style=file` applied cleanly to all created/edited files.
- [x] Standalone `g++ -std=c++20 -fno-exceptions -fno-rtti -Wall -Wextra -Werror -Wpedantic -Wshadow -fsanitize=address,undefined` compiles and passes `Tests/TestCryptoKeymaster.cpp`, `Tests/TestEsp32S3HalDrivers.cpp`, and `Tests/TestNetworkStack.cpp` with zero warnings.
- [x] FIPS 180-4 SHA-256 vectors (empty, `"abc"`, multi-block 56-byte message, streaming chunked update).
- [x] RFC 2104/4231 HMAC-SHA-256, RFC 5869 HKDF-SHA-256 TC1, RFC 6070/7914 PBKDF2-HMAC-SHA-256 vectors.
- [x] FIPS 197 AES-256 block, NIST SP 800-38A AES-256-CTR, NIST SP 800-38D AES-256-GCM (with AAD, tamper reject + plaintext zeroization).
- [x] NIST SP 800-90B startup gating, RCT stuck-sample fault, APT bias fault, fail-closed `Generate()`.
- [x] `KeymasterStore` Primary/Decoy/Panic PIN isolation, brute-force cooldown, lock/panic callbacks, checkpoint round-trip & corruption rejection.
- [x] `CryptoBackendHook` override + fallback invocation counts and `KeymasterStore` end-to-end verification.
- [x] `GbxWifiOsiFuncsTable` unbound safety + malloc/realloc/free/semphr/mutex/queue/timer/critical/getTimeUs round-trip.
- [x] `TlsRecordSession` bidirectional Seal/Open, AAD/header tamper zeroization, sequence mismatch rejection, and `KeyUpdate()` rotation.
- [x] Xtensa ESP32-S3 `-fsyntax-only` check passes on all new/edited `.cpp` files.
- [x] `python3 scripts/check_invariants.py --strict` exits 0 (`INVARIANTS OK (731 C/C++ files scanned, strict=True)`).
- [x] `python3 scripts/lint_embedded.py --strict` exits 0 (`LINT_EMBEDDED OK (0 issues across 731 files, strict=True)`).
