#include "gbx/Bootloader/FastbootProtocol.hpp"

#include <array>
#include <cstring>

#include "gbx/Bootloader/LockdownPolicy.hpp"
#include "gbx/Foundation/ByteOrder.hpp"

namespace gbx::bootloader
{

FastbootServer::FastbootServer(IBootFlashStorage& flash, IBootTransport& transport,
                               ISecurityHardware& security, IBootSystemActions& actions,
                               u8* staging, usize capacity) noexcept
    : m_flash(flash)
    , m_transport(transport)
    , m_security(security)
    , m_actions(actions)
    , m_store(flash)
    , m_staging(staging)
    , m_capacity(capacity)
{
    Reset();
}

void FastbootServer::Reset() noexcept
{
    m_rxMode = RxMode::Command;
    m_downloadExpected = 0;
    m_downloadReceived = 0;
    m_downloadStartMs = 0;
    m_downloadReady = false;
    m_lastDigest.fill(0);
    m_pendingReboot = FastbootPendingReboot::None;

    m_ui = FastbootUiState{};
    m_ui.connected = m_transport.IsConnected();
    m_ui.linkSpeedMbps = m_transport.LinkSpeedMbps();
    SetStatus("WAITING");
    MarkDirty();
}

void FastbootServer::SetStagingBuffer(u8* staging, usize capacity) noexcept
{
    m_staging = staging;
    m_capacity = capacity;
    m_downloadReady = false;
    m_downloadExpected = 0;
    m_downloadReceived = 0;
}

void FastbootServer::SetEd25519Verifier(Ed25519VerifyFn fn) noexcept
{
    m_verifier = fn;
}

bool FastbootServer::IsBusy() const noexcept
{
    return m_rxMode == RxMode::DownloadData ||
           m_ui.activeOperation == FastbootOperationKind::Flash ||
           m_ui.activeOperation == FastbootOperationKind::Erase;
}

bool FastbootServer::ConsumePendingReboot(FastbootPendingReboot& out) noexcept
{
    if (m_pendingReboot == FastbootPendingReboot::None)
    {
        return false;
    }

    out = m_pendingReboot;
    m_pendingReboot = FastbootPendingReboot::None;
    return true;
}

void FastbootServer::Poll() noexcept
{
    const bool nowConnected = m_transport.IsConnected();
    const u32 nowSpeed = m_transport.LinkSpeedMbps();

    if (nowConnected != m_ui.connected || nowSpeed != m_ui.linkSpeedMbps)
    {
        m_ui.connected = nowConnected;
        m_ui.linkSpeedMbps = nowSpeed;
        MarkDirty();
    }

    if (m_rxMode == RxMode::DownloadData)
    {
        PollDownloadBytes();
        return;
    }

    if (m_transport.AvailableBytes() == 0)
    {
        return;
    }

    char cmd[kFastbootMaxCommandBytes + 1]{};
    const usize got = m_transport.Read(reinterpret_cast<u8*>(cmd), kFastbootMaxCommandBytes);
    if (got == 0)
    {
        return;
    }

    usize len = got;
    while (len > 0 && (cmd[len - 1] == '\0' || cmd[len - 1] == '\n' || cmd[len - 1] == '\r'))
    {
        cmd[--len] = '\0';
    }
    cmd[len] = '\0';

    DispatchCommand(cmd, len);
}

void FastbootServer::DispatchCommand(const char* cmd, usize len) noexcept
{
    if (!cmd || len == 0)
    {
        SendFail("empty command");
        return;
    }

    SetCommandText("$ fastboot ", cmd);
    MarkDirty();

    TextBuffer<kFastbootMaxCommandBytes + 1> text(cmd);

    if (text.StartsWith("getvar:"))
    {
        HandleGetVar(cmd + 7);
    }
    else if (text.StartsWith("download:"))
    {
        HandleDownload(cmd + 9);
    }
    else if (text.StartsWith("flash:"))
    {
        HandleFlash(cmd + 6);
    }
    else if (text.StartsWith("erase:"))
    {
        HandleErase(cmd + 6);
    }
    else if (text.StartsWith("set_active:"))
    {
        HandleSetActive(cmd + 11);
    }
    else if (text.Equals("boot"))
    {
        HandleBoot();
    }
    else if (text.StartsWith("oem "))
    {
        HandleOem(cmd + 4);
    }
    else if (text.Equals("reboot"))
    {
        HandleRebootRequest(BootRequestMode::Normal, FastbootPendingReboot::System);
    }
    else if (text.Equals("reboot-recovery"))
    {
        HandleRebootRequest(BootRequestMode::Recovery, FastbootPendingReboot::Recovery);
    }
    else if (text.Equals("reboot-bootloader"))
    {
        HandleRebootRequest(BootRequestMode::Fastboot, FastbootPendingReboot::Bootloader);
    }
    else
    {
        SendFail("unknown command");
    }
}

void FastbootServer::HandleRebootRequest(BootRequestMode mode, FastbootPendingReboot rebootTarget,
                                         const char* okayMessage) noexcept
{
    BootControlBlock bcb{};
    if (!m_store.LoadControlBlock(bcb))
    {
        bcb = BootMetadataStore::DefaultControlBlock();
    }

    bcb.request_mode = mode;
    if (!m_store.CommitControlBlock(bcb).is_ok())
    {
        FailOperation("metadata commit failed");
        return;
    }
    m_pendingReboot = rebootTarget;
    SendOkay(okayMessage);
}

void FastbootServer::HandleGetVar(const char* name) noexcept
{
    m_ui.activeOperation = FastbootOperationKind::GetVar;

    if (std::strcmp(name, "all") == 0)
    {
        HandleGetVarAll();
        m_ui.activeOperation = FastbootOperationKind::None;
        return;
    }

    TextBuffer<48> val;
    if (LookupVar(name, val))
    {
        SendOkay(val.CStr());
    }
    else
    {
        SendFail("unknown variable");
    }

    m_ui.activeOperation = FastbootOperationKind::None;
}

void FastbootServer::HandleGetVarAll() noexcept
{
    static constexpr const char* kKeys[] = {
        "version",           "version-bootloader", "product",           "serialno",
        "current-slot",      "slot-count",         "slot-successful:a", "slot-successful:b",
        "slot-unbootable:a", "slot-unbootable:b",  "unlocked",          "secure",
        "max-download-size",
    };

    TextBuffer<48> val;
    for (const char* key : kKeys)
    {
        if (LookupVar(key, val))
        {
            EmitVar(key, val.CStr());
        }
    }

    for (const BootPartitionEntry& part : kDefaultFlashPartitionTable)
    {
        TextBuffer<40> sizeKey("partition-size:");
        sizeKey.Append(part.label);

        val.Clear();
        val.AppendHex(part.size_bytes, false, true, 1);
        EmitVar(sizeKey.CStr(), val.CStr());

        TextBuffer<40> typeKey("partition-type:");
        typeKey.Append(part.label);
        EmitVar(typeKey.CStr(), PartitionTypeName(part.id));
    }

    SendOkay();
}

bool FastbootServer::LookupVar(const char* name, TextBuffer<48>& outVal) noexcept
{
    outVal.Clear();
    if (!name)
    {
        return false;
    }

    TextBuffer<kFastbootMaxCommandBytes> key(name);

    if (key.Equals("version"))
    {
        outVal.Set("0.4");
        return true;
    }
    if (key.Equals("version-bootloader"))
    {
        outVal.Set("gbx-boot-1.0");
        return true;
    }
    if (key.Equals("product"))
    {
        outVal.Set("tdeck-plus");
        return true;
    }
    if (key.Equals("serialno"))
    {
        outVal.Set(m_actions.DeviceSerial());
        return true;
    }
    if (key.Equals("slot-count"))
    {
        outVal.Set("2");
        return true;
    }
    if (key.Equals("max-download-size"))
    {
        outVal.AppendHex(static_cast<u32>(m_capacity), false, true, 1);
        return true;
    }

    BootOtaMetadata meta{};
    const bool metaOk = m_store.LoadOta(meta);

    BootControlBlock bcb{};
    if (!m_store.LoadControlBlock(bcb))
    {
        bcb = BootMetadataStore::DefaultControlBlock();
    }

    const LockdownEvaluation eval = LockdownGuard::Evaluate(m_security.ReadSnapshot(), bcb);

    if (key.Equals("unlocked"))
    {
        outVal.Set(eval.effective_locked_status ? "no" : "yes");
        return true;
    }
    if (key.Equals("secure"))
    {
        outVal.Set(eval.effective_locked_status ? "yes" : "no");
        return true;
    }
    if (key.Equals("current-slot"))
    {
        if (!metaOk)
        {
            outVal.Set("unknown");
        }
        else
        {
            outVal.Set(meta.active_slot == BootSlotId::SlotB ? "b" : "a");
        }
        return true;
    }
    if (key.Equals("slot-successful:a") || key.Equals("slot-successful:b"))
    {
        const usize idx = (name[16] == 'b') ? 1 : 0;
        const bool ok =
            metaOk && meta.slots[idx].health_state == BootSlotHealthState::ConfirmedHealthy;
        outVal.Set(ok ? "yes" : "no");
        return true;
    }
    if (key.Equals("slot-unbootable:a") || key.Equals("slot-unbootable:b"))
    {
        const usize idx = (name[16] == 'b') ? 1 : 0;
        const bool unbootable = !metaOk || !meta.slots[idx].is_bootable();
        outVal.Set(unbootable ? "yes" : "no");
        return true;
    }
    if (key.StartsWith("partition-size:"))
    {
        const BootPartitionEntry* part = FindPartitionByName(name + 15);
        if (!part)
        {
            return false;
        }
        outVal.AppendHex(part->size_bytes, false, true, 1);
        return true;
    }
    if (key.StartsWith("partition-type:"))
    {
        const BootPartitionEntry* part = FindPartitionByName(name + 15);
        if (!part)
        {
            return false;
        }
        outVal.Set(PartitionTypeName(part->id));
        return true;
    }

    return false;
}

void FastbootServer::HandleDownload(const char* hexSize) noexcept
{
    u32 size = 0;
    if (!ParseHexU32(hexSize, size))
    {
        SendFail("invalid download size");
        return;
    }

    if (size == 0 || !m_staging || size > m_capacity)
    {
        SendFail("download exceeds staging buffer");
        return;
    }

    m_downloadExpected = size;
    m_downloadReceived = 0;
    m_downloadReady = false;
    m_downloadStartMs = m_actions.MonotonicMs();
    m_downloadSha.Reset();
    m_rxMode = RxMode::DownloadData;

    m_ui.activeOperation = FastbootOperationKind::Download;
    m_ui.downloadExpectedBytes = size;
    m_ui.downloadReceivedBytes = 0;
    m_ui.progressPercent = 0;
    m_ui.throughputKbps = 0;
    m_ui.etaSeconds = 0;
    m_ui.stepDownload = FastbootStepState::Active;
    m_ui.stepSha256 = FastbootStepState::Pending;
    m_ui.stepSignature = FastbootStepState::Pending;
    m_ui.stepWrite = FastbootStepState::Pending;
    SetStatus("DOWNLOADING");
    MarkDirty();

    TextBuffer<16> hexResp;
    hexResp.AppendHex(size, false, false, 8);
    SendResponse("DATA", hexResp.CStr());
}

void FastbootServer::PollDownloadBytes() noexcept
{
    while (m_downloadReceived < m_downloadExpected && m_transport.AvailableBytes() > 0)
    {
        const usize remaining = static_cast<usize>(m_downloadExpected - m_downloadReceived);
        const usize avail = m_transport.AvailableBytes();
        const usize request = (avail < remaining) ? avail : remaining;

        const usize got = m_transport.Read(m_staging + m_downloadReceived, request);
        if (got == 0)
        {
            break;
        }

        m_downloadSha.Update(m_staging + m_downloadReceived, got);
        m_downloadReceived += static_cast<u32>(got);

        m_ui.downloadReceivedBytes = m_downloadReceived;
        m_ui.progressPercent =
            static_cast<u8>((static_cast<u64>(m_downloadReceived) * 100) / m_downloadExpected);

        const u32 elapsedMs = m_actions.MonotonicMs() - m_downloadStartMs;
        if (elapsedMs > 0)
        {
            m_ui.throughputKbps = static_cast<u32>((static_cast<u64>(m_downloadReceived) * 1000) /
                                                   (static_cast<u64>(elapsedMs) * 1024));

            if (m_ui.throughputKbps > 0)
            {
                const u32 remBytes = m_downloadExpected - m_downloadReceived;
                m_ui.etaSeconds = remBytes / (m_ui.throughputKbps * 1024);
            }
        }

        MarkDirty();
    }

    if (m_downloadReceived < m_downloadExpected)
    {
        return;
    }

    m_downloadSha.Finalize(m_lastDigest);
    m_downloadReady = true;
    m_rxMode = RxMode::Command;

    m_ui.stepDownload = FastbootStepState::Okay;
    m_ui.progressPercent = 100;
    m_ui.etaSeconds = 0;
    m_ui.activeOperation = FastbootOperationKind::None;
    SetStatus("OKAY");
    MarkDirty();
    SendOkay();
}

void FastbootServer::HandleFlash(const char* partName) noexcept
{
    m_ui.activeOperation = FastbootOperationKind::Flash;
    CopyString(m_ui.targetLabel, sizeof(m_ui.targetLabel), partName);
    SetCommandText("$ fastboot flash ", partName);
    MarkDirty();

    if (!m_downloadReady || !m_staging || m_downloadExpected == 0)
    {
        FailOperation("no downloaded image");
        return;
    }

    const BootPartitionEntry* part = FindPartitionByName(partName);
    if (!part)
    {
        FailOperation("unknown partition");
        return;
    }

    TextBuffer<16> offsetText;
    offsetText.AppendHex(part->offset_bytes, true, true, 6);
    CopyString(m_ui.targetOffsetHex, sizeof(m_ui.targetOffsetHex), offsetText.View());

    BootControlBlock bcb{};
    if (!m_store.LoadControlBlock(bcb))
    {
        bcb = BootMetadataStore::DefaultControlBlock();
    }

    const LockdownEvaluation eval = LockdownGuard::Evaluate(m_security.ReadSnapshot(), bcb);
    const BootloaderLockState effectiveState =
        eval.effective_locked_status ? BootloaderLockState::ProductionLockdown : bcb.lock_state;

    Sha256Digest rawSha{};
    if (!VerifyStagedDigest(rawSha))
    {
        return;
    }

    usize writeLen = m_downloadExpected;
    Sha256Digest writeSha = rawSha;
    bool sigVerified = false;
    if (!CheckFlashSignature(bcb, effectiveState, writeLen, writeSha, sigVerified))
    {
        return;
    }

    if (!LockdownGuard::CanFlash(part->id, effectiveState, sigVerified))
    {
        m_ui.stepWrite = FastbootStepState::Fail;
        FailOperation("partition write blocked by policy");
        return;
    }

    if (writeLen > part->size_bytes)
    {
        m_ui.stepWrite = FastbootStepState::Fail;
        FailOperation("image exceeds partition size");
        return;
    }

    if (!WriteStagedImage(*part, writeLen))
    {
        return;
    }

    if (!VerifyFlashReadback(part->offset_bytes, writeLen, writeSha))
    {
        m_ui.stepWrite = FastbootStepState::Fail;
        FailOperation("flash readback sha256 mismatch");
        return;
    }

    // Commit A/B slot metadata only after 100% write + SHA-256 readback succeed.
    if (!CommitSlotMetadata(*part, writeLen, writeSha))
    {
        return;
    }

    m_downloadReady = false;
    m_ui.stepWrite = FastbootStepState::Okay;
    m_ui.progressPercent = 100;
    m_ui.etaSeconds = 0;
    m_ui.activeOperation = FastbootOperationKind::None;
    SetStatus("OKAY");
    MarkDirty();
    SendOkay();
}

bool FastbootServer::VerifyStagedDigest(Sha256Digest& outDigest) noexcept
{
    m_ui.stepSha256 = FastbootStepState::Active;
    Sha256::Compute(m_staging, m_downloadExpected, outDigest);

    if (!DigestEquals(outDigest, m_lastDigest))
    {
        m_ui.stepSha256 = FastbootStepState::Fail;
        FailOperation("staging sha256 mismatch");
        return false;
    }

    m_ui.stepSha256 = FastbootStepState::Okay;
    return true;
}

bool FastbootServer::CheckFlashSignature(const BootControlBlock& bcb,
                                         BootloaderLockState effectiveState, usize& outWriteLen,
                                         Sha256Digest& outWriteSha, bool& outSigVerified) noexcept
{
    if (effectiveState == BootloaderLockState::ProductionLockdown)
    {
        m_ui.stepSignature = FastbootStepState::Active;
        const SignatureCheckResult res = VerifySignaturePolicy(
            m_staging, m_downloadExpected, bcb, m_verifier, &outWriteLen, &outWriteSha);

        if (res != SignatureCheckResult::Verified)
        {
            m_ui.stepSignature = FastbootStepState::Fail;
            FailOperation(SignatureErrorMessage(res));
            return false;
        }

        m_ui.stepSignature = FastbootStepState::Okay;
        outSigVerified = true;
        return true;
    }

    // In DEV UNLOCKED mode allow raw binaries; still strip a valid signed trailer if present.
    BootImageSignatureEnvelope env{};
    if (ParseSignatureEnvelopeTrailer(m_staging, m_downloadExpected, env) && env.VerifyCrc32() &&
        env.payload_size_bytes == (m_downloadExpected - kBootSignatureEnvelopeBytes))
    {
        const SignatureCheckResult res = VerifySignaturePolicy(
            m_staging, m_downloadExpected, bcb, m_verifier, &outWriteLen, &outWriteSha);

        if (res == SignatureCheckResult::Verified)
        {
            m_ui.stepSignature = FastbootStepState::Okay;
            outSigVerified = true;
            return true;
        }
    }

    m_ui.stepSignature = FastbootStepState::Skipped;
    return true;
}

bool FastbootServer::WriteStagedImage(const BootPartitionEntry& part, usize writeLen) noexcept
{
    const u32 sectorBytes =
        (m_flash.SectorBytes() > 0) ? m_flash.SectorBytes() : kDefaultFlashSectorBytes;
    const u32 sectorsNeeded = static_cast<u32>((writeLen + sectorBytes - 1) / sectorBytes);

    m_ui.stepWrite = FastbootStepState::Active;
    m_ui.progressPercent = 0;
    m_ui.downloadReceivedBytes = 0;
    SetStatus("BUSY");
    const u32 writeStartMs = m_actions.MonotonicMs();
    MarkDirty();

    std::array<u8, 512> chunk{};
    for (u32 s = 0; s < sectorsNeeded; ++s)
    {
        const u32 sectorOffset = part.offset_bytes + (s * sectorBytes);
        if (!m_flash.EraseSector(sectorOffset).is_ok())
        {
            m_ui.stepWrite = FastbootStepState::Fail;
            FailOperation("flash erase failed");
            return false;
        }

        const usize sectorBase = static_cast<usize>(s) * sectorBytes;
        usize sectorWritten = 0;

        while (sectorWritten < sectorBytes && (sectorBase + sectorWritten) < writeLen)
        {
            const usize srcOffset = sectorBase + sectorWritten;
            const usize remImage = writeLen - srcOffset;
            const usize remSector = sectorBytes - sectorWritten;
            usize take = (remImage < chunk.size()) ? remImage : chunk.size();
            if (take > remSector)
            {
                take = remSector;
            }

            chunk.fill(0xFF);
            std::memcpy(chunk.data(), m_staging + srcOffset, take);

            const usize writeBytes =
                (take < chunk.size() && (take % 4) != 0) ? ((take + 3) & ~usize{3}) : take;

            const u32 targetOffset = sectorOffset + static_cast<u32>(sectorWritten);
            if (!m_flash.Write(targetOffset, chunk.data(), writeBytes).is_ok())
            {
                m_ui.stepWrite = FastbootStepState::Fail;
                FailOperation("flash write failed");
                return false;
            }

            sectorWritten += take;
            const usize done = srcOffset + take;
            m_ui.downloadReceivedBytes = static_cast<u32>(done);
            m_ui.progressPercent = static_cast<u8>((static_cast<u64>(done) * 100) / writeLen);
        }

        const u32 elapsedMs = m_actions.MonotonicMs() - writeStartMs;
        if (elapsedMs > 0)
        {
            m_ui.throughputKbps =
                static_cast<u32>((static_cast<u64>(m_ui.downloadReceivedBytes) * 1000) /
                                 (static_cast<u64>(elapsedMs) * 1024));
        }

        MarkDirty();
    }

    return true;
}

bool FastbootServer::VerifyFlashReadback(u32 offset, usize len,
                                         const Sha256Digest& expected) noexcept
{
    Sha256 hasher;
    std::array<u8, 512> chunk{};
    usize done = 0;

    while (done < len)
    {
        const usize take = ((len - done) < chunk.size()) ? (len - done) : chunk.size();
        if (!m_flash.Read(offset + static_cast<u32>(done), chunk.data(), take).is_ok())
        {
            return false;
        }

        hasher.Update(chunk.data(), take);
        done += take;
    }

    Sha256Digest actual{};
    hasher.Finalize(actual);
    return DigestEquals(actual, expected);
}

bool FastbootServer::CommitSlotMetadata(const BootPartitionEntry& part, usize writeLen,
                                        const Sha256Digest& writeSha) noexcept
{
    if (part.id != BootPartitionId::KernelSlotA && part.id != BootPartitionId::KernelSlotB)
    {
        return true;
    }

    BootOtaMetadata meta{};
    if (!m_store.LoadOta(meta))
    {
        meta = BootMetadataStore::DefaultOta();
    }

    const usize idx = (part.id == BootPartitionId::KernelSlotB) ? 1 : 0;
    BootSlotRecord& slot = meta.slots[idx];

    slot.health_state = BootSlotHealthState::PendingVerify;
    slot.remaining_boot_attempts =
        (meta.max_boot_attempts > 0) ? meta.max_boot_attempts : kDefaultMaxBootAttempts;
    slot.image_size_bytes = static_cast<u32>(writeLen);
    slot.image_crc32 = foundation::crc32_ieee(m_staging, writeLen);
    slot.image_sha256 = writeSha;

    if (!m_store.CommitOta(meta).is_ok())
    {
        m_ui.stepWrite = FastbootStepState::Fail;
        FailOperation("metadata commit failed");
        return false;
    }

    return true;
}

Status FastbootServer::ErasePartitionRange(const BootPartitionEntry& part) noexcept
{
    const u32 sectorBytes =
        (m_flash.SectorBytes() > 0) ? m_flash.SectorBytes() : kDefaultFlashSectorBytes;
    const u32 sectorCount = part.size_bytes / sectorBytes;

    for (u32 s = 0; s < sectorCount; ++s)
    {
        const Status st = m_flash.EraseSector(part.offset_bytes + (s * sectorBytes));
        if (!st.is_ok())
        {
            return st;
        }

        m_ui.progressPercent = static_cast<u8>((static_cast<u64>(s + 1) * 100) / sectorCount);
        MarkDirty();
    }

    return Status::ok();
}

Status FastbootServer::WipeUserData() noexcept
{
    const BootPartitionEntry* lfs = find_partition(BootPartitionId::LittleFsConfig);
    const BootPartitionEntry* xip = find_partition(BootPartitionId::FlashXipCache);
    if (!lfs || !xip)
    {
        return StatusCode::InternalError;
    }

    Status st = ErasePartitionRange(*lfs);
    if (!st.is_ok())
    {
        return st;
    }

    return ErasePartitionRange(*xip);
}

void FastbootServer::HandleErase(const char* partName) noexcept
{
    m_ui.activeOperation = FastbootOperationKind::Erase;
    CopyString(m_ui.targetLabel, sizeof(m_ui.targetLabel), partName);
    SetCommandText("$ fastboot erase ", partName);
    MarkDirty();

    const BootPartitionEntry* part = FindPartitionByName(partName);
    if (!part)
    {
        FailOperation("unknown partition");
        return;
    }

    BootControlBlock bcb{};
    if (!m_store.LoadControlBlock(bcb))
    {
        bcb = BootMetadataStore::DefaultControlBlock();
    }

    if (!LockdownGuard::CanErase(part->id, bcb.lock_state))
    {
        FailOperation("partition erase blocked by policy");
        return;
    }

    if (!ErasePartitionRange(*part).is_ok())
    {
        FailOperation("erase failed");
        return;
    }

    if (part->id == BootPartitionId::KernelSlotA || part->id == BootPartitionId::KernelSlotB)
    {
        BootOtaMetadata meta{};
        if (m_store.LoadOta(meta))
        {
            const usize idx = (part->id == BootPartitionId::KernelSlotB) ? 1 : 0;
            meta.slots[idx] = BootSlotRecord{};
            if (!m_store.CommitOta(meta).is_ok())
            {
                FailOperation("metadata commit failed");
                return;
            }
        }
    }

    m_ui.activeOperation = FastbootOperationKind::None;
    SetStatus("OKAY");
    MarkDirty();
    SendOkay();
}

void FastbootServer::HandleSetActive(const char* slotName) noexcept
{
    m_ui.activeOperation = FastbootOperationKind::SetActive;

    BootSlotId target = BootSlotId::SlotA;
    if (std::strcmp(slotName, "a") == 0 || std::strcmp(slotName, "A") == 0)
    {
        target = BootSlotId::SlotA;
    }
    else if (std::strcmp(slotName, "b") == 0 || std::strcmp(slotName, "B") == 0)
    {
        target = BootSlotId::SlotB;
    }
    else
    {
        FailOperation("invalid slot");
        return;
    }

    BootOtaMetadata meta{};
    if (!m_store.LoadOta(meta))
    {
        FailOperation("invalid boot_meta");
        return;
    }

    const usize idx = (target == BootSlotId::SlotB) ? 1 : 0;
    if (!meta.slots[idx].is_bootable())
    {
        FailOperation("slot not bootable");
        return;
    }

    meta.active_slot = target;
    if (!m_store.CommitOta(meta).is_ok())
    {
        FailOperation("metadata commit failed");
        return;
    }

    m_ui.activeOperation = FastbootOperationKind::None;
    SetStatus("OKAY");
    MarkDirty();
    SendOkay();
}

void FastbootServer::HandleBoot() noexcept
{
    m_ui.activeOperation = FastbootOperationKind::Boot;

    if (!m_downloadReady || !m_staging || m_downloadExpected == 0)
    {
        FailOperation("no staged image");
        return;
    }

    if (m_downloadExpected > m_actions.AvailablePsramBytes())
    {
        FailOperation("image exceeds available PSRAM");
        return;
    }

    BootControlBlock bcb{};
    if (!m_store.LoadControlBlock(bcb))
    {
        bcb = BootMetadataStore::DefaultControlBlock();
    }

    usize bootLen = m_downloadExpected;
    if (bcb.lock_state == BootloaderLockState::ProductionLockdown)
    {
        const SignatureCheckResult sig = VerifySignaturePolicy(m_staging, m_downloadExpected, bcb,
                                                               m_verifier, &bootLen, nullptr);
        if (sig != SignatureCheckResult::Verified)
        {
            FailOperation(SignatureErrorMessage(sig));
            return;
        }
    }

    SendOkay("booting");
    if (!m_actions.BootFromRam(m_staging, bootLen).is_ok())
    {
        FailOperation("boot from ram failed");
        return;
    }

    m_ui.activeOperation = FastbootOperationKind::None;
}

void FastbootServer::HandleOem(const char* args) noexcept
{
    TextBuffer<kFastbootMaxCommandBytes> cmd(args);

    if (cmd.Equals("unlock"))
    {
        m_ui.activeOperation = FastbootOperationKind::OemUnlock;

        BootControlBlock bcb{};
        if (!m_store.LoadControlBlock(bcb))
        {
            bcb = BootMetadataStore::DefaultControlBlock();
        }

        if (bcb.lock_state == BootloaderLockState::DevUnlocked)
        {
            m_ui.activeOperation = FastbootOperationKind::None;
            SendOkay("already unlocked");
            return;
        }

        bcb.flags |= kBcbFlagPendingWipeOnUnlock;
        if (!m_store.CommitControlBlock(bcb).is_ok())
        {
            FailOperation("metadata commit failed");
            return;
        }

        m_ui.pendingUnlockConfirm = true;
        SetStatus("CONFIRM ON DEVICE");
        MarkDirty();
        SendInfo("Confirm unlock with Trackball click on device");
        SendOkay("awaiting physical confirmation");
        m_ui.activeOperation = FastbootOperationKind::None;
        return;
    }

    if (cmd.Equals("lock"))
    {
        m_ui.activeOperation = FastbootOperationKind::OemLock;

        BootControlBlock bcb{};
        if (!m_store.LoadControlBlock(bcb))
        {
            bcb = BootMetadataStore::DefaultControlBlock();
        }

        const char* reason = nullptr;
        if (!LockdownGuard::RequestLock(bcb, m_security.ReadSnapshot(), reason))
        {
            FailOperation(reason ? reason : "production requirements not met");
            return;
        }

        if (!m_store.CommitControlBlock(bcb).is_ok())
        {
            FailOperation("metadata commit failed");
            return;
        }

        m_ui.activeOperation = FastbootOperationKind::None;
        SetStatus("LOCKED");
        MarkDirty();
        SendOkay("locked");
        return;
    }

    if (cmd.Equals("wipe-data"))
    {
        m_ui.activeOperation = FastbootOperationKind::OemWipeData;
        const Status st = WipeUserData();
        m_ui.activeOperation = FastbootOperationKind::None;

        if (!st.is_ok())
        {
            SendFail("wipe-data failed");
            return;
        }

        SetStatus("OKAY");
        MarkDirty();
        SendOkay();
        return;
    }

    if (cmd.Equals("recovery"))
    {
        m_ui.activeOperation = FastbootOperationKind::OemRecovery;
        HandleRebootRequest(BootRequestMode::Recovery, FastbootPendingReboot::Recovery,
                            "rebooting to recovery");
        m_ui.activeOperation = FastbootOperationKind::None;
        return;
    }

    SendFail("unknown oem command");
}

void FastbootServer::ConfirmPhysicalUnlock() noexcept
{
    if (!m_ui.pendingUnlockConfirm)
    {
        return;
    }

    BootControlBlock bcb{};
    if (!m_store.LoadControlBlock(bcb))
    {
        bcb = BootMetadataStore::DefaultControlBlock();
    }

    UnlockFlowState flow;
    flow.Begin(bcb);
    if (!flow.ConfirmPhysical(bcb).is_ok())
    {
        return;
    }

    const bool wipeOk = WipeUserData().is_ok();
    if (!flow.CompleteAfterWipe(bcb, wipeOk).is_ok())
    {
        return;
    }

    if (!m_store.CommitControlBlock(bcb).is_ok())
    {
        FailOperation("metadata commit failed");
        return;
    }
    m_ui.pendingUnlockConfirm = false;
    SetStatus("DEV UNLOCKED");
    MarkDirty();
}

void FastbootServer::CancelPhysicalUnlock() noexcept
{
    if (!m_ui.pendingUnlockConfirm)
    {
        return;
    }

    BootControlBlock bcb{};
    if (m_store.LoadControlBlock(bcb))
    {
        UnlockFlowState flow;
        flow.Begin(bcb);
        flow.Cancel(bcb);
        if (!m_store.CommitControlBlock(bcb).is_ok())
        {
            m_actions.LogLine("[Fastboot] Warning: failed to commit unlock cancel");
        }
    }

    m_ui.pendingUnlockConfirm = false;
    SetStatus("UNLOCK CANCELED");
    MarkDirty();
}

void FastbootServer::SendResponse(const char* prefix, const char* message) noexcept
{
    TextBuffer<kFastbootMaxCommandBytes + 1> packet(prefix);
    packet.Append(message);
    (void)m_transport.Write(reinterpret_cast<const u8*>(packet.CStr()), packet.Length());
}

void FastbootServer::SendOkay(const char* message) noexcept
{
    SendResponse("OKAY", message);
}

void FastbootServer::SendFail(const char* message) noexcept
{
    SendResponse("FAIL", message);
    SetStatus(message);
    MarkDirty();
}

void FastbootServer::SendInfo(const char* message) noexcept
{
    SendResponse("INFO", message);
}

void FastbootServer::EmitVar(const char* key, const char* val) noexcept
{
    TextBuffer<kFastbootMaxCommandBytes> line(key);
    line.Append(": ");
    line.Append(val);
    SendInfo(line.CStr());
}

void FastbootServer::SetCommandText(const char* prefix, const char* arg) noexcept
{
    TextBuffer<sizeof(m_ui.commandText)> buf(prefix);
    buf.Append(arg);
    CopyString(m_ui.commandText, sizeof(m_ui.commandText), buf.View());
}

void FastbootServer::SetStatus(const char* text) noexcept
{
    CopyString(m_ui.statusLine, sizeof(m_ui.statusLine), text);
}

void FastbootServer::FailOperation(const char* message) noexcept
{
    m_ui.activeOperation = FastbootOperationKind::None;
    SendFail(message);
}

const BootPartitionEntry* FastbootServer::FindPartitionByName(const char* name) noexcept
{
    if (!name)
    {
        return nullptr;
    }

    for (const BootPartitionEntry& part : kDefaultFlashPartitionTable)
    {
        if (std::strcmp(part.label, name) == 0)
        {
            return &part;
        }
    }

    return nullptr;
}

const char* FastbootServer::PartitionTypeName(BootPartitionId id) noexcept
{
    if (id == BootPartitionId::LittleFsConfig)
    {
        return "littlefs";
    }

    return "raw";
}

const char* FastbootServer::SignatureErrorMessage(SignatureCheckResult res) noexcept
{
    switch (res)
    {
    case SignatureCheckResult::Verified:
        return "ok";
    case SignatureCheckResult::EnvelopeMissing:
        return "missing signature envelope";
    case SignatureCheckResult::EnvelopeCorrupt:
        return "corrupt signature envelope";
    case SignatureCheckResult::DigestMismatch:
        return "payload sha256 mismatch";
    case SignatureCheckResult::OwnerKeyMissing:
        return "owner key missing";
    case SignatureCheckResult::VerifierUnavailable:
        return "ed25519 verifier unavailable";
    case SignatureCheckResult::SignatureInvalid:
        return "invalid ed25519 signature";
    }

    return "signature check failed";
}

} // namespace gbx::bootloader
