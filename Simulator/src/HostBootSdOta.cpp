/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Simulator — Host Linux Harness
 * Module: gbx_sim
 * File:   HostBootSdOta.cpp
 *
 * Host Recovery SD OTA update probing, streaming `OtaUpdateManager` staging,
 * and Rescue Mass Storage overlay helpers for `HostBootModeRunner`.
 */

#include "gbx/Simulator/HostBootModeRunner.hpp"

#include <cstring>

#include "TDeckStorageClock.hpp"
#include "gbx/Bootloader/BootEd25519.hpp"
#include "gbx/Bootloader/OtaUpdateManager.hpp"

namespace gbx::simulator
{
namespace
{

namespace bl = gbx::bootloader;

struct VfsStreamCtx
{
    system_image::TDeckStorageClock* sc{nullptr};
    kernel::virtual_file_system::VfsDescriptor fd{
        kernel::virtual_file_system::kInvalidVfsDescriptor};
    std::uint64_t offset{0ULL};
};

bl::usize ReadVfsOtaStream(void* ctx, bl::u8* dst, bl::usize maxBytes) noexcept
{
    auto* s = static_cast<VfsStreamCtx*>(ctx);
    const auto caller = system_image::VfsStorageFileAdapter::SystemCaller();
    const auto n = s->sc->Vfs().Read(s->fd, caller.processId, s->offset, std::span{dst, maxBytes});
    if (!n.has_value())
    {
        return 0U;
    }
    s->offset += n.value();
    return n.value();
}

} // namespace

void HostBootModeRunner::ProbeSdUpdate() noexcept
{
    m_state.sdUpdate = {};
    constexpr std::string_view kOtaPath = "/sd/update/gearbox_ota.bin";
    std::memcpy(m_state.sdUpdate.path, kOtaPath.data(), kOtaPath.size());
    if (m_storageClock == nullptr)
    {
        std::memcpy(m_state.sdUpdate.reason, "SD unavailable", 15U);
        return;
    }
    m_state.sdUpdate.sd_mounted = true;
    const auto st =
        m_storageClock->Vfs().Stat(kOtaPath, system_image::VfsStorageFileAdapter::SystemCaller());
    if (!st.has_value() || st->sizeBytes == 0U)
    {
        std::memcpy(m_state.sdUpdate.reason, "OTA package not found", 22U);
        return;
    }
    m_state.sdUpdate.package_present = true;
    m_state.sdUpdate.package_size_bytes = static_cast<bl::u32>(st->sizeBytes);
    std::memcpy(m_state.sdUpdate.reason, "Ready to verify & flash", 24U);
}

void HostBootModeRunner::ExecuteSdUpdate() noexcept
{
    ProbeSdUpdate();
    if (!m_state.sdUpdate.package_present || m_storageClock == nullptr)
    {
        m_menu.MarkDirty();
        return;
    }
    const auto caller = system_image::VfsStorageFileAdapter::SystemCaller();
    const auto fd = m_storageClock->Vfs().Open("/sd/update/gearbox_ota.bin", GBX_OPEN_READ, caller);
    if (!fd.has_value())
    {
        std::memcpy(m_state.sdUpdate.reason, "Open OTA failed", 16U);
        m_menu.MarkDirty();
        return;
    }
    VfsStreamCtx sctx{m_storageClock, fd.value(), 0ULL};
    std::span<bl::u8, bl::OtaUpdateManager::kChunkBytes> otaBuf{m_staging.data(),
                                                                bl::OtaUpdateManager::kChunkBytes};
    bl::OtaUpdateManager ota{m_flash, otaBuf, {}};
    bl::OtaCommitResult res{};
    const auto st =
        ota.ApplyFromStream(&ReadVfsOtaStream, &sctx, 2U, m_state.sdUpdate.package_size_bytes, 0U,
                            m_state.bcb, &bl::BootEd25519Verify, false, res);
    (void)m_storageClock->Vfs().Close(fd.value(), caller.processId);
    m_state.sdUpdate.sha256_match = st.is_ok();
    std::memcpy(m_state.sdUpdate.reason, st.is_ok() ? "OTA staged OK" : "OTA verify failed",
                st.is_ok() ? 14U : 18U);
    if (st.is_ok())
    {
        m_state.otaValid = m_store.LoadOta(m_state.ota);
    }
    SyncMenuContext();
    m_menu.MarkDirty();
}

void HostBootModeRunner::ExecuteRescueMassStorage() noexcept
{
    if (m_storageClock != nullptr)
    {
        (void)m_storageClock->SyncAllMounted();
    }
    m_rescueMscActive = true;
    m_menu.MarkDirty();
}

} // namespace gbx::simulator
