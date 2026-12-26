/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Services (World1)
 * Module: GbxEnvironment
 * File:   MeshStorageAdapter.hpp
 *
 * Atomic persistent storage adapter for /sd/mesh node database and stack selection.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Api/MeshRadio/MeshNodeDirectory.hpp"
#include "gbx/Environment/MeshRadioService/MeshStackPersister.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::environment::mesh_radio_service
{

// Abstract atomic file persistence boundary for /sd/mesh/ files (VFS or host test store).
class IMeshFileStore
{
public:
    virtual ~IMeshFileStore() = default;

    [[nodiscard]] virtual foundation::Status
    WriteFileAtomic(std::string_view path, std::span<const std::uint8_t> bytes) noexcept = 0;

    [[nodiscard]] virtual foundation::Expected<std::size_t>
    ReadFile(std::string_view path, std::span<std::uint8_t> destination) noexcept = 0;
};

// Persists MeshNodeDirectory and MeshStackSnapshot to /sd/mesh/ using caller-supplied
// scratch buffers (zero internal DRAM static arrays) with CRC-32 CheckpointEnvelope integrity.
class MeshStorageAdapter
{
public:
    static constexpr std::string_view kNodeDbPath = "/sd/mesh/nodedb.gbx";
    static constexpr std::string_view kStackStatePath = "/sd/mesh/stack.gbx";

    explicit MeshStorageAdapter(IMeshFileStore& fileStore) noexcept;

    [[nodiscard]] foundation::Status
    SaveNodeDirectory(const api::mesh_radio::MeshNodeDirectory& directory,
                      std::span<std::uint8_t> envelopeBuf,
                      std::span<std::uint8_t> scratchBuf) noexcept;

    [[nodiscard]] foundation::Status
    LoadNodeDirectory(api::mesh_radio::MeshNodeDirectory& directory,
                      std::span<std::uint8_t> readBuf) noexcept;

    [[nodiscard]] foundation::Status SaveStackSnapshot(const MeshStackSnapshot& snapshot,
                                                       std::span<std::uint8_t> envelopeBuf,
                                                       std::span<std::uint8_t> scratchBuf) noexcept;

    [[nodiscard]] foundation::Status LoadStackSnapshot(MeshStackSnapshot& outSnapshot,
                                                       std::span<std::uint8_t> readBuf) noexcept;

private:
    IMeshFileStore& m_store;
};

} // namespace gbx::environment::mesh_radio_service
