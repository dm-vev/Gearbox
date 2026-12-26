/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Bootloader (World0)
 * Module: GbxBootloader
 * File:   BootMetadataCodec.hpp
 *
 * Internal declarations for deterministic little-endian flash codecs shared
 * between BootControlBlock.cpp and BootMetadataStore.cpp.
 */
#pragma once

#include <array>

#include "gbx/Bootloader/BootControlBlock.hpp"

namespace gbx::bootloader::internal
{

void SerializeOta(const BootOtaMetadata& meta,
                  std::array<u8, sizeof(BootOtaMetadata)>& out) noexcept;
bool DeserializeOta(const std::array<u8, sizeof(BootOtaMetadata)>& raw,
                    BootOtaMetadata& out) noexcept;

void SerializeControlBlock(const BootControlBlock& bcb,
                           std::array<u8, sizeof(BootControlBlock)>& out) noexcept;
bool DeserializeControlBlock(const std::array<u8, sizeof(BootControlBlock)>& raw,
                             BootControlBlock& out) noexcept;

void SerializeEventLog(const BootEventLog& log, std::array<u8, sizeof(BootEventLog)>& out) noexcept;
bool DeserializeEventLog(const std::array<u8, sizeof(BootEventLog)>& raw,
                         BootEventLog& out) noexcept;

} // namespace gbx::bootloader::internal
