/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Daemon (World1)
 * Module: GbxEnvironment
 * File:   SecurityVaultService.hpp
 *
 * World1 security vault daemon providing encrypted credential storage,
 * TOTP generation, SSH agent operations, session unlock, and panic wipe.
 *
 * Invariants:
 *   - Uses Layer 2 Api/ and Libraries/{Foundation,Coroutines} only.
 *   - Secret buffers remain zeroized on lock, error, or destruction.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <utility>

#include "gbx/Api/Ipc/EventBusClient.hpp"
#include "gbx/Api/Ipc/RpcServer.hpp"
#include "gbx/Api/Ipc/ServiceDirectory.hpp"
#include "gbx/Api/Security/AeadCipher.hpp"
#include "gbx/Api/Security/DigitalSignature.hpp"
#include "gbx/Api/Security/EmergencyWipeClient.hpp"
#include "gbx/Api/Security/HashDigest.hpp"
#include "gbx/Api/Security/HmacAuthenticator.hpp"
#include "gbx/Api/Security/KeePassReader.hpp"
#include "gbx/Api/Security/KeyDerivation.hpp"
#include "gbx/Api/Security/KeyStoreClient.hpp"
#include "gbx/Api/Security/SecureBuffer.hpp"
#include "gbx/Api/Security/SessionUnlockClient.hpp"
#include "gbx/Api/Security/SshAgentClient.hpp"
#include "gbx/Api/Security/TotpGenerator.hpp"
#include "gbx/Api/Security/UserSessionKind.hpp"
#include "gbx/Api/Security/VaultEntry.hpp"
#include "gbx/Api/Security/VaultSession.hpp"
#include "gbx/Api/Storage/Directory.hpp"
#include "gbx/Api/Storage/File.hpp"
#include "gbx/Api/Storage/OpenOptions.hpp"
#include "gbx/Api/Storage/Path.hpp"
#include "gbx/Api/System/Clock.hpp"
#include "gbx/Api/System/EventLoop.hpp"
#include "gbx/Api/System/Process.hpp"
#include "gbx/Coroutines/Executor.hpp"
#include "gbx/Coroutines/Task.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Optional.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/StrongId.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::environment::security_vault_service {

struct VaultLeaseTokenIdTag {};
using VaultLeaseTokenId = foundation::StrongId<VaultLeaseTokenIdTag, std::uint64_t>;

enum class UnlockEvaluationResult : std::uint8_t {
  EnteredPrimaryOwnerSession = 0U,
  EnteredDecoySession = 1U,
  TriggeredCoercionPanicAction = 2U,
  RejectedInvalidCredential = 3U,
  RejectedCooldownActive = 4U,
  TriggeredBruteForceExhaustionWipe = 5U,
};

struct UnlockAttemptReceipt {
  UnlockEvaluationResult outcome{UnlockEvaluationResult::RejectedInvalidCredential};
  api::security::SessionStateSnapshot session_state{};
  api::security::EmergencyAction executed_emergency_action{
      api::security::EmergencyAction::Disabled};
};

enum class UnlockKdfAlgorithm : std::uint8_t {
  Argon2idHardwareBound = 0U,
  Pbkdf2HmacSha256HardwareBound = 1U,
};

// Enrolled verifier digest slot (`HmacSha256(KDF(eFuse_HMAC(secret), salt), domain_tag)`).
struct EnrolledCredentialSlot {
  bool configured{false};
  std::array<std::uint8_t, 16U> salt{};
  api::security::Sha256DigestValue verifier_digest{};

  void zeroize() noexcept {
    api::security::secure_zero_bytes(salt);
    api::security::secure_zero_bytes(verifier_digest.bytes);
    configured = false;
  }
};

// World1 Lock Screen, Primary/Decoy `SecurityDomainId` Session Authority, Argon2id Vault / `.kdbx`
// Broker, TOTP 2FA Generator, Isolated SSH Agent, and Panic Wipe Daemon:
//   - Evaluates unlock attempts across Primary, Decoy, and Coercion/Panic slots in constant-time
//     branch-free order so neither timing nor error codes leak Decoy or Panic PIN existence
//   - Enforces exponential brute-force cooldowns and optional failed-attempt cryptographic wipe
//   - Manages auto-sealing `VaultLeaseTokenId` unlocked sessions (wiping derived master keys
//     immediately on lock, idle timeout, or client process exit)
//   - Serves RFC 6238 TOTP codes with RTC clock-health verification and isolated Ed25519 SSH
//     challenge signing without ever exposing private keys to Terminal / SFTP client processes
class SecurityVaultService {
 public:
  static constexpr std::size_t kMaxOpenVaultLeases = 4U;
  static constexpr std::size_t kMaxSshIdentities = 8U;
  static constexpr std::size_t kMaxTrackedKeySlots = 24U;
  static constexpr std::uint32_t kDefaultPbkdf2Iterations = 100'000U;
  static constexpr foundation::Duration kManualPanicConfirmTtl =
      foundation::Duration::from_seconds(10);
  static constexpr std::string_view kServiceName = "gbx.env.security_vault";
  static constexpr std::string_view kFlashVerifiersConfigPath =
      "/flash/config/vault_verifiers.bin";
  static constexpr std::string_view kSdVaultContainerPath = "/sd/pim/vault.gbxv";
  static constexpr std::string_view kSdSystemCacheRoot = "/sd/sys/cache";
  static constexpr std::string_view kVerifierDomainLabel = "gbx.unlock.verifier.v2";

  SecurityVaultService() noexcept : event_loop_(frame_pool_) {
    session_state_.session_kind = api::security::UserSessionKind::Locked;
    session_state_.active_security_domain =
        api::security::SessionDomainMapper::to_security_domain(
            api::security::UserSessionKind::Locked);
  }

  SecurityVaultService(const SecurityVaultService&) = delete;
  SecurityVaultService& operator=(const SecurityVaultService&) = delete;
  ~SecurityVaultService() noexcept { seal_all_open_vaults(); }

  [[nodiscard]] api::system::EventLoop& event_loop() noexcept { return event_loop_; }
  [[nodiscard]] const api::security::SessionStateSnapshot& session_state() const noexcept {
    return session_state_;
  }
  [[nodiscard]] const api::security::EmergencyPolicyConfiguration& emergency_policy()
      const noexcept {
    return emergency_policy_;
  }
  [[nodiscard]] const api::security::Argon2idParameters& unlock_kdf_parameters() const noexcept {
    return unlock_kdf_params_;
  }
  [[nodiscard]] UnlockKdfAlgorithm unlock_kdf_algorithm() const noexcept {
    return unlock_kdf_algorithm_;
  }

  // Configures the memory-hard Argon2id (or PBKDF2-HMAC-SHA256 fallback) unlock verifier KDF.
  [[nodiscard]] foundation::Status configure_unlock_kdf(
      const api::security::Argon2idParameters& argon2_params,
      UnlockKdfAlgorithm algorithm = UnlockKdfAlgorithm::Argon2idHardwareBound,
      std::uint32_t pbkdf2_iterations = kDefaultPbkdf2Iterations) noexcept {
    const foundation::Status st = argon2_params.validate();
    if (!st.is_ok()) {
      return st;
    }
    if (pbkdf2_iterations < api::security::Pbkdf2HmacSha256::kMinimumRecommendedIterations ||
        pbkdf2_iterations > api::security::Pbkdf2HmacSha256::kMaximumIterationsOnTarget) {
      return foundation::StatusCode::OutOfRange;
    }
    unlock_kdf_params_ = argon2_params;
    unlock_kdf_algorithm_ = algorithm;
    pbkdf2_iterations_ = pbkdf2_iterations;
    return foundation::Status::ok();
  }

  // Binds the isolated KeyStore client and ESP32-S3 eFuse HMAC key slot used to pepper unlock
  // PINs before KDF stretching, ensuring offline Flash dumps cannot brute-force 4..8 digit PINs.
  void bind_hardware_keystore(api::security::KeyStoreClient keystore_client,
                              api::security::KeySlotId efuse_hmac_binding_slot = {}) noexcept {
    keystore_client_ = std::move(keystore_client);
    efuse_pin_binding_slot_ = efuse_hmac_binding_slot;
  }

  // Registers a persistent KeyStore slot that must be cryptographically erased on Panic Wipe.
  [[nodiscard]] foundation::Status track_key_slot_for_emergency_erase(
      api::security::KeySlotId slot_id) noexcept {
    if (!slot_id.is_valid()) {
      return foundation::StatusCode::InvalidArgument;
    }
    for (std::size_t idx = 0U; idx < tracked_key_slot_count_; ++idx) {
      if (tracked_key_slots_[idx] == slot_id) {
        return foundation::Status::ok();
      }
    }
    if (tracked_key_slot_count_ >= kMaxTrackedKeySlots) {
      return foundation::StatusCode::QuotaExceeded;
    }
    tracked_key_slots_[tracked_key_slot_count_++] = slot_id;
    return foundation::Status::ok();
  }

  // Enrolls a salted verifier for Primary, Decoy, or Panic PIN/passphrase slots.
  [[nodiscard]] foundation::Status enroll_verifier_slot(
      api::security::UserSessionKind target_kind,
      bool is_panic_pin_slot,
      std::span<const std::uint8_t, 16U> salt,
      std::span<const std::uint8_t> pin_or_passphrase) noexcept {
    if (pin_or_passphrase.size() < 4U || pin_or_passphrase.size() > 64U) {
      return foundation::StatusCode::InvalidArgument;
    }
    const auto digest = compute_salted_verifier(salt, pin_or_passphrase);
    if (!digest.has_value()) {
      return digest.error();
    }

    EnrolledCredentialSlot* target = nullptr;
    if (is_panic_pin_slot) {
      target = &panic_slot_;
      emergency_policy_.panic_pin_enrolled = true;
    } else if (target_kind == api::security::UserSessionKind::PrimaryOwnerSession) {
      target = &primary_slot_;
      session_state_.credential_configured = true;
    } else if (target_kind == api::security::UserSessionKind::DecoyPlausibleDeniabilitySession) {
      target = &decoy_slot_;
    } else {
      return foundation::StatusCode::InvalidArgument;
    }

    std::memcpy(target->salt.data(), salt.data(), 16U);
    std::memcpy(target->verifier_digest.bytes.data(), digest.value().data(),
                target->verifier_digest.bytes.size());
    target->configured = true;
    return foundation::Status::ok();
  }

  [[nodiscard]] foundation::Status configure_emergency_policy(
      const api::security::EmergencyPolicyConfiguration& policy) noexcept {
    const foundation::Status st = policy.validate();
    if (!st.is_ok()) {
      return st;
    }
    emergency_policy_ = policy;
    session_state_.backoff.emergency_threshold_armed =
        (policy.failed_unlock_wipe_threshold != 0U);
    return foundation::Status::ok();
  }

  // Constant-time 3-slot evaluation (Primary, Decoy, Panic) so timing never reveals whether Decoy
  // or Coercion PINs are enrolled.
  [[nodiscard]] UnlockAttemptReceipt evaluate_unlock_attempt(
      std::span<const std::uint8_t> candidate_secret,
      foundation::MonotonicTime now) noexcept {
    UnlockAttemptReceipt receipt{};
    session_state_.last_input_activity = now;

    if (now < session_state_.backoff.next_attempt_permitted_at) {
      session_state_.backoff.active_cooldown_remaining =
          session_state_.backoff.next_attempt_permitted_at - now;
      receipt.outcome = UnlockEvaluationResult::RejectedCooldownActive;
      receipt.session_state = session_state_;
      return receipt;
    }
    session_state_.backoff.active_cooldown_remaining = foundation::Duration::zero();

    // Always compute all 3 verifier hashes regardless of which slots are configured!
    const bool primary_hit =
        verify_slot_constant_time(primary_slot_, candidate_secret) && primary_slot_.configured;
    const bool decoy_hit =
        verify_slot_constant_time(decoy_slot_, candidate_secret) && decoy_slot_.configured;
    const bool panic_hit =
        verify_slot_constant_time(panic_slot_, candidate_secret) && panic_slot_.configured;

    if (panic_hit) {
      execute_emergency_countermeasure_internal(emergency_policy_.panic_pin_action, now);
      receipt.outcome = UnlockEvaluationResult::TriggeredCoercionPanicAction;
      receipt.executed_emergency_action = emergency_policy_.panic_pin_action;
      receipt.session_state = session_state_;
      return receipt;
    }

    if (primary_hit || decoy_hit) {
      const api::security::UserSessionKind entered =
          primary_hit ? api::security::UserSessionKind::PrimaryOwnerSession
                      : api::security::UserSessionKind::DecoyPlausibleDeniabilitySession;
      if (session_state_.session_kind != entered) {
        seal_all_open_vaults();
      }
      session_state_.session_kind = entered;
      session_state_.active_security_domain =
          api::security::SessionDomainMapper::to_security_domain(entered);
      session_state_.unlocked_since = now;
      reset_backoff_counters();
      receipt.outcome = primary_hit ? UnlockEvaluationResult::EnteredPrimaryOwnerSession
                                    : UnlockEvaluationResult::EnteredDecoySession;
      receipt.session_state = session_state_;
      return receipt;
    }

    // Invalid credential: increment failure counters, check brute-force wipe threshold, apply backoff.
    ++session_state_.backoff.consecutive_failed_attempts;
    if (emergency_policy_.failed_unlock_wipe_threshold != 0U) {
      const std::uint16_t limit = emergency_policy_.failed_unlock_wipe_threshold;
      if (session_state_.backoff.consecutive_failed_attempts >= limit) {
        execute_emergency_countermeasure_internal(
            emergency_policy_.brute_force_exhaustion_action, now);
        receipt.outcome = UnlockEvaluationResult::TriggeredBruteForceExhaustionWipe;
        receipt.executed_emergency_action = emergency_policy_.brute_force_exhaustion_action;
        receipt.session_state = session_state_;
        return receipt;
      }
      session_state_.backoff.remaining_attempts_before_emergency_action =
          static_cast<std::uint16_t>(limit - session_state_.backoff.consecutive_failed_attempts);
    }

    const foundation::Duration cooldown =
        compute_unlock_cooldown(session_state_.backoff.consecutive_failed_attempts);
    session_state_.backoff.active_cooldown_remaining = cooldown;
    session_state_.backoff.next_attempt_permitted_at = now + cooldown;
    receipt.outcome = UnlockEvaluationResult::RejectedInvalidCredential;
    receipt.session_state = session_state_;
    return receipt;
  }

  void lock_session(api::security::LockReason reason, foundation::MonotonicTime now) noexcept {
    seal_all_open_vaults();
    session_state_.session_kind = api::security::UserSessionKind::Locked;
    session_state_.active_security_domain =
        api::security::SessionDomainMapper::to_security_domain(
            api::security::UserSessionKind::Locked);
    session_state_.last_lock_reason = reason;
    session_state_.last_input_activity = now;
  }

  // --- Auto-Sealing Argon2id Vault Lease Management ---

  [[nodiscard]] foundation::Expected<VaultLeaseTokenId> open_vault_lease(
      api::system::ProcessId caller_pid,
      std::span<const std::uint8_t> master_passphrase,
      std::span<const std::uint8_t, 16U> container_salt,
      const api::security::Argon2idParameters& kdf_params,
      foundation::Duration auto_seal_timeout,
      foundation::MonotonicTime now) noexcept {
    const auto policy =
        api::security::SessionDomainMapper::policy_for(session_state_.session_kind);
    if (!policy.allows_vault_unlock) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::AccessDenied});
    }
    const foundation::Status kdf_valid = kdf_params.validate();
    if (!kdf_valid.is_ok()) {
      return foundation::unexpected(kdf_valid);
    }

    auto derived = api::security::Argon2idKeyDeriver::derive_key_256(
        kdf_params, master_passphrase, container_salt);
    if (!derived.has_value()) {
      return foundation::unexpected(derived.error());
    }

    for (auto& slot : vault_leases_) {
      if (!slot.active) {
        const VaultLeaseTokenId lease_id{next_vault_lease_id_++};
        slot.active = true;
        slot.lease_id = lease_id;
        slot.owner_pid = caller_pid;
        slot.domain = session_state_.active_security_domain;
        slot.auto_seal_timeout = auto_seal_timeout;
        slot.seal_deadline = now + auto_seal_timeout;
        slot.master_key = std::move(derived).value();
        return lease_id;
      }
    }
    return foundation::unexpected(foundation::Status{foundation::StatusCode::QuotaExceeded});
  }

  [[nodiscard]] coroutines::Task<foundation::Expected<VaultLeaseTokenId>> async_open_vault_lease(
      api::system::ProcessId caller_pid,
      std::span<const std::uint8_t> master_passphrase,
      std::span<const std::uint8_t, 16U> container_salt,
      api::security::Argon2idParameters kdf_params,
      foundation::Duration auto_seal_timeout,
      foundation::MonotonicTime now) noexcept {
    co_await event_loop_.schedule();
    co_return open_vault_lease(caller_pid, master_passphrase, container_salt, kdf_params,
                               auto_seal_timeout, now);
  }

  void seal_vault_lease(VaultLeaseTokenId lease_id) noexcept {
    for (auto& slot : vault_leases_) {
      if (slot.active && slot.lease_id == lease_id) {
        slot.master_key.zeroize();
        slot = ActiveVaultLeaseSlot{};
      }
    }
  }

  void seal_all_open_vaults() noexcept {
    for (auto& slot : vault_leases_) {
      slot.master_key.zeroize();
      slot = ActiveVaultLeaseSlot{};
    }
  }

  std::size_t reap_idle_vaults_and_check_autolock(foundation::MonotonicTime now) noexcept {
    std::size_t sealed = 0U;
    for (auto& slot : vault_leases_) {
      if (slot.active && now >= slot.seal_deadline) {
        slot.master_key.zeroize();
        slot = ActiveVaultLeaseSlot{};
        ++sealed;
      }
    }
    if (session_state_.is_unlocked() &&
        session_state_.last_input_activity.nanoseconds() > 0ULL &&
        (now - session_state_.last_input_activity) >= session_state_.auto_lock_idle_timeout) {
      lock_session(api::security::LockReason::IdleTimeoutExpired, now);
    }
    return sealed;
  }

  // --- RFC 6238 TOTP & Isolated SSH Challenge Signing ---

  [[nodiscard]] foundation::Expected<api::security::TotpCodeSample> generate_totp_for_secret(
      std::span<const std::uint8_t> raw_totp_secret,
      const api::security::TotpConfiguration& totp_cfg,
      const api::system::UtcTimestamp& utc_now) const noexcept {
    if (session_state_.is_locked()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::AccessDenied});
    }
    return api::security::TotpGenerator::generate_totp_at(raw_totp_secret, totp_cfg, utc_now);
  }

  [[nodiscard]] foundation::Expected<api::security::SshSignaturePacket> sign_ssh_challenge_in_slot(
      api::security::KeySlotId key_slot,
      std::span<const std::uint8_t> ssh_challenge) const noexcept;

  // --- Two-Phase Armed Emergency Wipe ---

  [[nodiscard]] foundation::Expected<api::security::ArmedEmergencyConfirmation> arm_emergency_wipe(
      api::security::EmergencyAction action,
      std::uint64_t csprng_nonce,
      foundation::MonotonicTime now) noexcept {
    if (action == api::security::EmergencyAction::Disabled || csprng_nonce == 0ULL) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    armed_confirmation_ = api::security::ArmedEmergencyConfirmation{
        csprng_nonce,
        action,
        foundation::Deadline::after(now, kManualPanicConfirmTtl),
    };
    return armed_confirmation_;
  }

  [[nodiscard]] foundation::Status execute_armed_emergency_wipe(
      const api::security::ArmedEmergencyConfirmation& confirmation,
      foundation::MonotonicTime now) noexcept {
    if (!armed_confirmation_.is_valid() ||
        confirmation.confirmation_nonce != armed_confirmation_.confirmation_nonce ||
        confirmation.armed_action != armed_confirmation_.armed_action) {
      return foundation::StatusCode::AuthenticationFailed;
    }
    if (armed_confirmation_.expires_at.is_expired(now)) {
      armed_confirmation_ = api::security::ArmedEmergencyConfirmation{};
      return foundation::StatusCode::TimedOut;
    }
    const api::security::EmergencyAction action = armed_confirmation_.armed_action;
    armed_confirmation_ = api::security::ArmedEmergencyConfirmation{};
    execute_emergency_countermeasure_internal(action, now);
    return foundation::Status::ok();
  }

  [[nodiscard]] coroutines::Task<foundation::Status> run_service_loop(
      api::ipc::ServiceDirectory& directory,
      api::ipc::EventBusClient& event_bus) noexcept;

 private:
  struct ActiveVaultLeaseSlot {
    bool active{false};
    VaultLeaseTokenId lease_id{};
    api::system::ProcessId owner_pid{};
    api::system::SecurityDomainId domain{api::system::SecurityDomainId::default_user_domain()};
    foundation::Duration auto_seal_timeout{foundation::Duration::from_seconds(120)};
    foundation::MonotonicTime seal_deadline{};
    api::security::SecureKey256 master_key{};
  };

  [[nodiscard]] foundation::Expected<api::security::SecureKey256> compute_salted_verifier(
      std::span<const std::uint8_t, 16U> salt,
      std::span<const std::uint8_t> secret) const noexcept {
    // Step 1: Hardware eFuse HMAC secret binding when the KeyStore eFuse slot is connected.
    // Mixing `salt || secret` through the hardware-bound HMAC slot defeats offline brute-force
    // against extracted internal Flash images.
    api::security::SecureBuffer<80U> kdf_input{};
    if (keystore_client_.is_connected() && efuse_pin_binding_slot_.is_valid()) {
      api::security::SecureBuffer<80U> binding_msg{};
      if (!binding_msg.append(salt).is_ok() || !binding_msg.append(secret).is_ok()) {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::BufferTooSmall});
      }
      const auto hw_pepper =
          keystore_client_.hmac_with_slot(efuse_pin_binding_slot_, binding_msg.bytes());
      if (!hw_pepper.has_value()) {
        return foundation::unexpected(hw_pepper.error());
      }
      const foundation::Status st = kdf_input.assign(hw_pepper.value().bytes);
      if (!st.is_ok()) {
        return foundation::unexpected(st);
      }
    } else {
      // Domain-separated software HMAC pre-mixing when no physical eFuse slot is bound (e.g. host).
      const auto pre_mix = api::security::HmacSha256::compute(salt, secret);
      if (!pre_mix.has_value()) {
        return foundation::unexpected(pre_mix.error());
      }
      const foundation::Status st = kdf_input.assign(pre_mix.value().bytes);
      if (!st.is_ok()) {
        return foundation::unexpected(st);
      }
    }

    // Step 2: Memory-hard Argon2id (or PBKDF2-HMAC-SHA256) key stretching.
    api::security::SecureKey256 stretched{};
    if (unlock_kdf_algorithm_ == UnlockKdfAlgorithm::Argon2idHardwareBound) {
      auto argon_res = api::security::Argon2idKeyDeriver::derive_key_256(
          unlock_kdf_params_, kdf_input.bytes(), salt);
      if (argon_res.has_value()) {
        stretched = std::move(argon_res).value();
      } else if (argon_res.error().code() == foundation::StatusCode::NotSupported) {
        const foundation::Status rsz = stretched.resize_zeroed(32U);
        if (!rsz.is_ok()) {
          return foundation::unexpected(rsz);
        }
        const foundation::Status pbkdf_st = api::security::Pbkdf2HmacSha256::derive_key(
            kdf_input.bytes(), salt, pbkdf2_iterations_, stretched.writable_bytes());
        if (!pbkdf_st.is_ok()) {
          return foundation::unexpected(pbkdf_st);
        }
      } else {
        return foundation::unexpected(argon_res.error());
      }
    } else {
      const foundation::Status rsz = stretched.resize_zeroed(32U);
      if (!rsz.is_ok()) {
        return foundation::unexpected(rsz);
      }
      const foundation::Status pbkdf_st = api::security::Pbkdf2HmacSha256::derive_key(
          kdf_input.bytes(), salt, pbkdf2_iterations_, stretched.writable_bytes());
      if (!pbkdf_st.is_ok()) {
        return foundation::unexpected(pbkdf_st);
      }
    }

    // Step 3: Domain-separated final verifier MAC so the stretched key is never stored raw.
    const auto domain_bytes = std::span<const std::uint8_t>{
        reinterpret_cast<const std::uint8_t*>(kVerifierDomainLabel.data()),
        kVerifierDomainLabel.size()};
    const auto final_mac = api::security::HmacSha256::compute(stretched.bytes(), domain_bytes);
    if (!final_mac.has_value()) {
      return foundation::unexpected(final_mac.error());
    }
    api::security::SecureKey256 verifier{};
    const foundation::Status assign_st = verifier.assign(final_mac.value().bytes);
    if (!assign_st.is_ok()) {
      return foundation::unexpected(assign_st);
    }
    return verifier;
  }

  [[nodiscard]] bool verify_slot_constant_time(
      const EnrolledCredentialSlot& slot,
      std::span<const std::uint8_t> candidate_secret) const noexcept {
    const auto computed = compute_salted_verifier(slot.salt, candidate_secret);
    if (!computed.has_value()) {
      return false;
    }
    return api::security::constant_time_equals(computed.value().bytes(),
                                               slot.verifier_digest.bytes);
  }

  [[nodiscard]] static constexpr foundation::Duration compute_unlock_cooldown(
      std::uint16_t failures) noexcept {
    if (failures < 3U) {
      return foundation::Duration::zero();
    }
    if (failures == 3U) {
      return foundation::Duration::from_seconds(5);
    }
    if (failures == 4U) {
      return foundation::Duration::from_seconds(15);
    }
    if (failures == 5U) {
      return foundation::Duration::from_seconds(60);
    }
    return foundation::Duration::from_seconds(300);
  }

  void reset_backoff_counters() noexcept {
    session_state_.backoff.consecutive_failed_attempts = 0U;
    session_state_.backoff.active_cooldown_remaining = foundation::Duration::zero();
    session_state_.backoff.next_attempt_permitted_at = foundation::MonotonicTime{};
    session_state_.backoff.remaining_attempts_before_emergency_action =
        emergency_policy_.failed_unlock_wipe_threshold;
  }

  static void scrub_and_unlink_file(std::string_view raw_path) noexcept {
    const auto parsed = api::storage::Path::parse_normalized(raw_path);
    if (!parsed.has_value()) {
      return;
    }
    auto opened = api::storage::File::open(
        parsed.value(), api::storage::OpenOptions{}.read(true).write(true));
    if (opened.has_value()) {
      const auto attr = opened.value().attributes();
      const std::uint64_t total_len = attr.has_value() ? attr.value().size_bytes : 0ULL;
      std::array<std::uint8_t, 256U> zero_chunk{};
      std::uint64_t written = 0ULL;
      while (written < total_len) {
        const std::uint64_t rem = total_len - written;
        const std::size_t step = (rem < zero_chunk.size()) ? static_cast<std::size_t>(rem)
                                                           : zero_chunk.size();
        if (!opened.value()
                 .write_all_at(written, std::span<const std::uint8_t>{zero_chunk.data(), step})
                 .is_ok()) {
          break;
        }
        written += step;
      }
      (void)opened.value().sync_all();
      (void)opened.value().close();
    }
    (void)api::storage::Directory::remove_file(parsed.value());
  }

  // Bounded iterative directory purge (depth <= 2) with small stack frames (< 1 KB) for
  // scrubbing `/sd/sys/cache/*` offline messaging and AI caches during emergency wipe.
  static void purge_cache_directory_bounded(std::string_view dir_path,
                                            std::uint8_t remaining_depth) noexcept {
    const auto parsed_dir = api::storage::Path::parse_normalized(dir_path);
    if (!parsed_dir.has_value()) {
      return;
    }
    auto dir_res = api::storage::Directory::open(parsed_dir.value());
    if (!dir_res.has_value()) {
      return;
    }
    for (const api::storage::DirectoryEntry& entry : dir_res.value()) {
      const auto child_path = parsed_dir.value().join(entry.name());
      if (!child_path.has_value()) {
        continue;
      }
      if (entry.is_directory()) {
        if (remaining_depth > 0U) {
          purge_cache_directory_bounded(child_path.value().view(),
                                        static_cast<std::uint8_t>(remaining_depth - 1U));
        }
        (void)api::storage::Directory::remove_empty_directory(child_path.value());
      } else {
        scrub_and_unlink_file(child_path.value().view());
      }
    }
  }

  void persist_cryptographic_key_erasure(bool erase_binding_slot) noexcept {
    if (keystore_client_.is_connected()) {
      for (std::size_t idx = 0U; idx < tracked_key_slot_count_; ++idx) {
        if (tracked_key_slots_[idx].is_valid()) {
          (void)keystore_client_.delete_slot(tracked_key_slots_[idx]);
        }
      }
      if (erase_binding_slot && efuse_pin_binding_slot_.is_valid()) {
        (void)keystore_client_.delete_slot(efuse_pin_binding_slot_);
        efuse_pin_binding_slot_ = api::security::KeySlotId{};
      }
    }
    tracked_key_slot_count_ = 0U;
    scrub_and_unlink_file(kFlashVerifiersConfigPath);
  }

  void purge_sd_vault_and_offline_caches() noexcept {
    scrub_and_unlink_file(kSdVaultContainerPath);
    if (emergency_policy_.purge_sd_mail_telegram_ai_caches) {
      purge_cache_directory_bounded(kSdSystemCacheRoot, 2U);
    }
  }

  void execute_emergency_countermeasure_internal(api::security::EmergencyAction action,
                                                 foundation::MonotonicTime now) noexcept {
    seal_all_open_vaults();
    switch (action) {
      case api::security::EmergencyAction::Disabled:
        break;
      case api::security::EmergencyAction::SwitchToDecoySessionSilently:
        session_state_.session_kind =
            api::security::UserSessionKind::DecoyPlausibleDeniabilitySession;
        session_state_.active_security_domain =
            api::security::SessionDomainMapper::to_security_domain(
                api::security::UserSessionKind::DecoyPlausibleDeniabilitySession);
        session_state_.unlocked_since = now;
        reset_backoff_counters();
        break;
      case api::security::EmergencyAction::ZeroizeMasterKeysIntoDecoyReboot:
        primary_slot_.zeroize();
        persist_cryptographic_key_erasure(/*erase_binding_slot=*/false);
        purge_sd_vault_and_offline_caches();
        session_state_.session_kind =
            api::security::UserSessionKind::DecoyPlausibleDeniabilitySession;
        session_state_.active_security_domain =
            api::security::SessionDomainMapper::to_security_domain(
                api::security::UserSessionKind::DecoyPlausibleDeniabilitySession);
        break;
      case api::security::EmergencyAction::CryptographicVaultKeyErase:
        primary_slot_.zeroize();
        decoy_slot_.zeroize();
        panic_slot_.zeroize();
        persist_cryptographic_key_erasure(/*erase_binding_slot=*/true);
        purge_sd_vault_and_offline_caches();
        session_state_.credential_configured = false;
        emergency_policy_.panic_pin_enrolled = false;
        lock_session(api::security::LockReason::EmergencyActionTriggered, now);
        break;
    }
  }

  coroutines::CoroutineFramePool<128U, 32U, 256U, 16U, 512U, 8U> frame_pool_{};
  api::system::EventLoop event_loop_;

  api::security::KeyStoreClient keystore_client_{};
  api::security::KeySlotId efuse_pin_binding_slot_{};
  std::array<api::security::KeySlotId, kMaxTrackedKeySlots> tracked_key_slots_{};
  std::size_t tracked_key_slot_count_{0U};

  api::security::Argon2idParameters unlock_kdf_params_{
      api::security::Argon2idParameters::tdeck_interactive_unlock()};
  UnlockKdfAlgorithm unlock_kdf_algorithm_{UnlockKdfAlgorithm::Argon2idHardwareBound};
  std::uint32_t pbkdf2_iterations_{kDefaultPbkdf2Iterations};

  EnrolledCredentialSlot primary_slot_{};
  EnrolledCredentialSlot decoy_slot_{};
  EnrolledCredentialSlot panic_slot_{};

  api::security::SessionStateSnapshot session_state_{};
  api::security::EmergencyPolicyConfiguration emergency_policy_{};
  api::security::ArmedEmergencyConfirmation armed_confirmation_{};

  std::array<ActiveVaultLeaseSlot, kMaxOpenVaultLeases> vault_leases_{};
  std::uint64_t next_vault_lease_id_{1ULL};
};

}  // namespace gbx::environment::security_vault_service
