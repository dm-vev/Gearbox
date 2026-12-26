/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Bootloader (World0)
 * Module: GbxBootloader
 * File:   FastbootProtocol.cpp
 *
 * Core FastbootServer poll loop, command dispatcher, binary download receiver,
 * and protocol packet framing over caller-provided staging RAM.
 */
#include "gbx/Bootloader/FastbootProtocol.hpp"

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

    // Strip trailing NUL/CR/LF so serial and USB bulk hosts behave identically.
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
                m_ui.etaSeconds =
                    (m_downloadExpected - m_downloadReceived) / (m_ui.throughputKbps * 1024);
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

} // namespace gbx::bootloader
