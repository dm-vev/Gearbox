/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Simulator — Host Linux Harness
 * Module: gbx_sim
 * File:   HostSdImporter.hpp
 *
 * Recursive zero-heap host directory importer copying user files (ROMs, music,
 * books, maps, OTA packages) directly into the virtual FAT32 `/sd/` image.
 */

#pragma once

#include <cstddef>
#include <string_view>

#include "TDeckStorageClock.hpp"

namespace gbx::simulator
{

/// @brief Recursively imports regular files from `hostDir` into VFS `/sd/...`.
/// @return Number of files imported into `/sd/`.
[[nodiscard]] std::size_t
ImportHostDirectoryToSd(std::string_view hostDir,
                        system_image::TDeckStorageClock& storageClock) noexcept;

} // namespace gbx::simulator
