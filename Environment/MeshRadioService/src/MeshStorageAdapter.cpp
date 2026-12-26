/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Services (World1)
 * Module: GbxEnvironment
 * File:   MeshStorageAdapter.cpp
 *
 * Atomic persistent storage adapter for /sd/mesh node database and stack selection.
 */

#include "gbx/Environment/MeshRadioService/MeshStorageAdapter.hpp"

namespace gbx::environment::mesh_radio_service
{

MeshStorageAdapter::MeshStorageAdapter(IMeshFileStore& fileStore) noexcept
    : m_store(fileStore)
{
}

foundation::Status
MeshStorageAdapter::SaveNodeDirectory(const api::mesh_radio::MeshNodeDirectory& directory,
                                      std::span<std::uint8_t> envelopeBuf,
                                      std::span<std::uint8_t> scratchBuf) noexcept
{
    const auto len = directory.SaveCheckpoint(envelopeBuf, scratchBuf);
    if (!len.has_value())
    {
        return len.error();
    }
    return m_store.WriteFileAtomic(kNodeDbPath,
                                   std::span<const std::uint8_t>{envelopeBuf.data(), *len});
}

foundation::Status
MeshStorageAdapter::LoadNodeDirectory(api::mesh_radio::MeshNodeDirectory& directory,
                                      std::span<std::uint8_t> readBuf) noexcept
{
    const auto len = m_store.ReadFile(kNodeDbPath, readBuf);
    if (!len.has_value())
    {
        return len.error();
    }
    return directory.RestoreCheckpoint(std::span<const std::uint8_t>{readBuf.data(), *len});
}

foundation::Status
MeshStorageAdapter::SaveStackSnapshot(const MeshStackSnapshot& snapshot,
                                      std::span<std::uint8_t> envelopeBuf,
                                      std::span<std::uint8_t> scratchBuf) noexcept
{
    const auto len = MeshStackPersister::SaveState(snapshot, envelopeBuf, scratchBuf);
    if (!len.has_value())
    {
        return len.error();
    }
    return m_store.WriteFileAtomic(kStackStatePath,
                                   std::span<const std::uint8_t>{envelopeBuf.data(), *len});
}

foundation::Status MeshStorageAdapter::LoadStackSnapshot(MeshStackSnapshot& outSnapshot,
                                                         std::span<std::uint8_t> readBuf) noexcept
{
    const auto len = m_store.ReadFile(kStackStatePath, readBuf);
    if (!len.has_value())
    {
        return len.error();
    }
    return MeshStackPersister::LoadState(std::span<const std::uint8_t>{readBuf.data(), *len},
                                         outSnapshot);
}

} // namespace gbx::environment::mesh_radio_service
