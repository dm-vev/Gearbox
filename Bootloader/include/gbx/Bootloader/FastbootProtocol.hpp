#pragma once

#include "gbx/Bootloader/BootControlBlock.hpp"
#include "gbx/Bootloader/BootCrypto.hpp"
#include "gbx/Bootloader/BootPartitionTable.hpp"
#include "gbx/Bootloader/BootPlatform.hpp"
#include "gbx/Bootloader/BootTypes.hpp"

namespace gbx::bootloader
{

inline constexpr u16 kFastbootUsbVendorId = 0x18D1;
inline constexpr u16 kFastbootUsbProductId = 0x4EE0;
inline constexpr u8 kFastbootUsbClass = 0xFF;
inline constexpr u8 kFastbootUsbSubClass = 0x42;
inline constexpr u8 kFastbootUsbProtocol = 0x03;
inline constexpr u8 kFastbootBulkOutEndpoint = 0x01;
inline constexpr u8 kFastbootBulkInEndpoint = 0x81;
inline constexpr u16 kFastbootBulkMaxPacket = 64;

inline constexpr usize kFastbootMaxCommandBytes = 64;

enum class FastbootOperationKind : u8
{
    None = 0,
    GetVar = 1,
    Download = 2,
    Flash = 3,
    Erase = 4,
    SetActive = 5,
    Boot = 6,
    OemUnlock = 7,
    OemLock = 8,
    OemWipeData = 9,
    OemRecovery = 10,
    Reboot = 11,
};

enum class FastbootStepState : u8
{
    Pending = 0,
    Active = 1,
    Okay = 2,
    Fail = 3,
    Skipped = 4,
};

enum class FastbootPendingReboot : u8
{
    None = 0,
    System = 1,
    Recovery = 2,
    Bootloader = 3,
    PowerOff = 4,
};

struct FastbootUiState
{
    bool connected{false};
    u32 linkSpeedMbps{12};
    FastbootOperationKind activeOperation{FastbootOperationKind::None};
    u32 downloadExpectedBytes{0};
    u32 downloadReceivedBytes{0};
    u8 progressPercent{0};
    u32 throughputKbps{0};
    u32 etaSeconds{0};
    bool pendingUnlockConfirm{false};
    bool dirty{true};
    FastbootStepState stepDownload{FastbootStepState::Pending};
    FastbootStepState stepSha256{FastbootStepState::Pending};
    FastbootStepState stepSignature{FastbootStepState::Pending};
    FastbootStepState stepWrite{FastbootStepState::Pending};
    char commandText[64]{};
    char statusLine[64]{};
    char targetLabel[24]{};
    char targetOffsetHex[16]{};
};

class FastbootServer
{
public:
    FastbootServer(IBootFlashStorage& flash, IBootTransport& transport, ISecurityHardware& security,
                   IBootSystemActions& actions, u8* staging, usize capacity) noexcept;

    void Reset() noexcept;
    void Poll() noexcept;

    const FastbootUiState& UiState() const noexcept { return m_ui; }
    void ClearDirty() noexcept { m_ui.dirty = false; }
    bool ConsumePendingReboot(FastbootPendingReboot& out) noexcept;

    void ConfirmPhysicalUnlock() noexcept;
    void CancelPhysicalUnlock() noexcept;
    void SetEd25519Verifier(Ed25519VerifyFn fn) noexcept;
    void SetStagingBuffer(u8* staging, usize capacity) noexcept;

    bool IsBusy() const noexcept;

private:
    enum class RxMode : u8
    {
        Command = 0,
        DownloadData = 1,
    };

    void DispatchCommand(const char* cmd, usize len) noexcept;
    void HandleGetVar(const char* name) noexcept;
    void HandleGetVarAll() noexcept;
    void HandleDownload(const char* hexSize) noexcept;
    void HandleFlash(const char* partName) noexcept;
    void HandleErase(const char* partName) noexcept;
    void HandleSetActive(const char* slotName) noexcept;
    void HandleBoot() noexcept;
    void HandleOem(const char* args) noexcept;
    void HandleRebootRequest(BootRequestMode mode, FastbootPendingReboot rebootTarget,
                             const char* okayMessage = "") noexcept;

    void PollDownloadBytes() noexcept;

    bool VerifyStagedDigest(Sha256Digest& outDigest) noexcept;
    bool CheckFlashSignature(const BootControlBlock& bcb, BootloaderLockState effectiveState,
                             usize& outWriteLen, Sha256Digest& outWriteSha,
                             bool& outSigVerified) noexcept;
    bool WriteStagedImage(const BootPartitionEntry& part, usize writeLen) noexcept;
    bool VerifyFlashReadback(u32 offset, usize len, const Sha256Digest& expected) noexcept;
    bool CommitSlotMetadata(const BootPartitionEntry& part, usize writeLen,
                            const Sha256Digest& writeSha) noexcept;

    [[nodiscard]] Status ErasePartitionRange(const BootPartitionEntry& part) noexcept;
    [[nodiscard]] Status WipeUserData() noexcept;

    void SendResponse(const char* prefix, const char* message) noexcept;
    void SendOkay(const char* message = "") noexcept;
    void SendFail(const char* message) noexcept;
    void SendInfo(const char* message) noexcept;
    void EmitVar(const char* key, const char* val) noexcept;
    bool LookupVar(const char* name, TextBuffer<48>& outVal) noexcept;

    void SetCommandText(const char* prefix, const char* arg) noexcept;
    void SetStatus(const char* text) noexcept;
    void FailOperation(const char* message) noexcept;
    void MarkDirty() noexcept { m_ui.dirty = true; }

    static const BootPartitionEntry* FindPartitionByName(const char* name) noexcept;
    static const char* PartitionTypeName(BootPartitionId id) noexcept;
    static const char* SignatureErrorMessage(SignatureCheckResult res) noexcept;

    IBootFlashStorage& m_flash;
    IBootTransport& m_transport;
    ISecurityHardware& m_security;
    IBootSystemActions& m_actions;
    BootMetadataStore m_store;

    u8* m_staging{nullptr};
    usize m_capacity{0};
    Ed25519VerifyFn m_verifier{nullptr};

    RxMode m_rxMode{RxMode::Command};
    u32 m_downloadExpected{0};
    u32 m_downloadReceived{0};
    u32 m_downloadStartMs{0};
    bool m_downloadReady{false};
    Sha256 m_downloadSha{};
    Sha256Digest m_lastDigest{};
    FastbootPendingReboot m_pendingReboot{FastbootPendingReboot::None};
    FastbootUiState m_ui{};
};

} // namespace gbx::bootloader
